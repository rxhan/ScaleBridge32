// ScaleBridge32 web UI – vanilla JS, no framework.
"use strict";

const LANG = (navigator.language || "de").slice(0, 2);
const STR = Object.assign({}, I18N.de, I18N[LANG] || {});
const t = (k) => STR[k] || k;

const $ = (sel, root = document) => root.querySelector(sel);
const $$ = (sel, root = document) => Array.from(root.querySelectorAll(sel));

function h(tag, attrs = {}, ...children) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v === undefined || v === null || v === false) continue;
    if (k === "class") el.className = v;
    else if (k === "style") el.style.cssText = v;  // CSSOM: allowed by the CSP, a style attribute is not
    else if (k.startsWith("on")) el.addEventListener(k.slice(2), v);
    else if (v === true) el.setAttribute(k, "");
    else el.setAttribute(k, v);
  }
  for (const c of children.flat(Infinity)) {
    if (c === null || c === undefined || c === false) continue;
    el.append(c instanceof Node ? c : document.createTextNode(String(c)));
  }
  return el;
}

function applyI18n(root = document) {
  $$("[data-i18n]", root).forEach((el) => { el.textContent = t(el.dataset.i18n); });
  $$("[data-i18n-placeholder]", root).forEach((el) => { el.placeholder = t(el.dataset.i18nPlaceholder); });
}

// ------------------------------------------------------------------ API
class ApiError extends Error {
  constructor(status, message) { super(message); this.status = status; }
}

async function api(method, url, body) {
  const opts = { method, headers: { "X-SB32": "1" }, credentials: "same-origin" };
  if (body !== undefined) {
    opts.headers["Content-Type"] = "application/json";
    opts.body = JSON.stringify(body);
  }
  const res = await fetch(url, opts);
  let data = {};
  try { data = await res.json(); } catch (_) { /* empty body */ }
  if (res.status === 401 && url !== "/api/login") { showLogin(); throw new ApiError(401, t("login.title")); }
  if (!res.ok) throw new ApiError(res.status, data.error || res.statusText);
  return data;
}

let toastTimer;
function toast(msg, isError = false) {
  const el = $("#toast");
  el.textContent = msg;
  el.className = isError ? "error" : "";
  el.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { el.hidden = true; }, isError ? 6000 : 3000);
}

function dialog(text, { input = false, value = "", type = "text" } = {}) {
  return new Promise((resolve) => {
    const d = $("#dialog");
    $("#dialog-text").textContent = text;
    const inp = $("#dialog-input");
    inp.hidden = !input;
    inp.type = type;
    inp.value = value;
    d.onclose = () => resolve(d.returnValue === "ok" ? (input ? inp.value : true) : null);
    d.showModal();
    if (input) inp.focus();
  });
}

const fmtTime = (ts) => (ts ? new Date(ts * 1000).toLocaleString() : t("common.never"));
const fmtNum = (v, unit, digits = 1) => (v === undefined || v === null ? "–" : `${Number(v).toFixed(digits)} ${unit}`);
function fmtDuration(s) {
  const d = Math.floor(s / 86400), hh = Math.floor((s % 86400) / 3600), mm = Math.floor((s % 3600) / 60);
  return (d ? `${d} d ` : "") + `${hh} h ${mm} min`;
}
function formData(form) { return Object.fromEntries(new FormData(form).entries()); }

// ------------------------------------------------------------------ routing
const pages = ["status", "wifi", "scale", "runalyze", "power", "mqtt", "system", "log"];
let current = null;
let timer = null;

function showPage(name) {
  $$(".page").forEach((p) => { p.hidden = p.id !== `page-${name}`; });
  $$("#nav a").forEach((a) => a.classList.toggle("active", a.getAttribute("href") === `#${name}`));
  clearInterval(timer);
  timer = null;
  if (current === "log" && name !== "log") stopLog();
  current = name;
  const loader = loaders[name];
  if (loader) loader();
}

function route() {
  const name = location.hash.slice(1);
  showPage(pages.includes(name) ? name : "status");
}

function showLogin() {
  $("#nav").hidden = true;
  showPage("login");
  $("#login-form input").focus();
}

// ------------------------------------------------------------------ status
function card(title, rows) {
  return h("div", { class: "card" }, h("h2", {}, title),
    h("dl", {}, rows.filter(Boolean).map(([k, v, cls]) => [h("dt", {}, k), h("dd", { class: cls }, v)])));
}

function readingDetails(m) {
  const parts = m.systolic
    ? [m.pulse && `${t("m.pulse")} ${m.pulse}/min`, m.irregular && t("m.irregular")]
    : [["fat", "%"], ["water", "%"], ["muscle", "%"], ["bone", "kg"]].map(([k, u]) => m[k] && `${t(`m.${k}`)} ${fmtNum(m[k], u)}`);
  // non-breaking inside each value: lines break only between the values
  return parts.filter(Boolean).map((p) => p.replace(/ /g, "\u00a0")).join(" · ") || "–";
}

async function loadStatus() {
  const s = await api("GET", "/api/status");
  const w = s.wifi, b = s.ble, u = s.upload;
  const cards = $("#status-cards");
  cards.replaceChildren(...[
    card(t("status.wifi"), [
      [t("wifi.ssid"), w.ssid || "–"],
      [t("status.state"), w.connected ? `${t("status.connected")} (${w.rssi} dBm)` : t("status.disconnected"), w.connected ? "ok" : "warn"],
      ["IP", w.ip],
      [t("wifi.hostname"), `${w.hostname}.local`],
      w.ap && [t("status.apActive"), w.apSsid, "warn"],
      [t("status.time"), s.timeValid ? fmtTime(s.time) : t("status.noTime"), s.timeValid ? "" : "warn"],
    ]),
    card(t("status.ble"), [
      [t("wifi.mac"), b.scale || t("status.noScale")],
      [t("status.state"), t(`ble.${b.state}`)],
      [t("status.lastContact"), fmtTime(b.lastContact)],
    ]),
    b.bp && card(t("status.bp"), [
      [t("wifi.mac"), b.bp],
      [t("status.lastContact"), fmtTime(b.bpLastContact)],
      b.bpBattery !== undefined && [t("status.battery"), `${b.bpBattery} %`, b.bpBattery < 20 ? "warn" : ""],
    ]),
    card(t("status.upload"), [
      [t("status.queue"), `${u.queued} / ${u.capacity}`, u.queued ? "warn" : "ok"],
      [t("status.uploaded"), u.uploaded],
      [t("status.failed"), u.failed],
      [t("status.lastSuccess"), fmtTime(u.lastSuccess)],
      u.nextAttemptIn > 0 && [t("status.nextAttempt"), `${u.nextAttemptIn} s`],
      u.lastError && [t("status.lastError"), u.lastError, "err"],
    ]),
    s.power && card(t("nav.power"), powerRows(s.power).concat(s.mqtt && s.mqtt.enabled ? [[
      "MQTT", s.mqtt.persistent ? (s.mqtt.connected ? t("mqtt.connected") : t("mqtt.disconnected")) : t("mqtt.onDemand"),
      s.mqtt.lastError ? "err" : (s.mqtt.connected || !s.mqtt.persistent ? "ok" : "warn")]] : [])),
    card(t("status.system"), [
      [t("status.firmware"), `${s.version} (${s.env})`],
      [t("status.uptime"), fmtDuration(s.uptime)],
      [t("status.heap"), `${Math.round(s.heap.free / 1024)} KB (${t("status.heapMin")} ${Math.round(s.heap.min / 1024)} KB)`],
    ]),
  ].filter(Boolean));
  // weighings and blood pressure readings in one list, newest first
  const all = s.recent.concat(s.recentBp || []).sort((x, y) => y.time - x.time);
  $("#recent tbody").replaceChildren(...all.map((m) => h("tr", {},
    h("td", {}, fmtTime(m.time)), h("td", {}, m.name || `#${m.person}`),
    h("td", {}, h("strong", {}, m.systolic ? `${m.systolic}/${m.diastolic} mmHg` : fmtNum(m.weight, "kg", 2)),
      h("div", { class: "muted small" }, t(m.systolic ? "m.bp" : "m.weight"))),
    h("td", { class: "wrap" }, readingDetails(m)),
    h("td", { class: `st${m.status}` }, t(`m.s${m.status}`)))));
  $("#recent-empty").hidden = all.length > 0;
}

// ------------------------------------------------------------------ wifi
async function scanWifi(listEl, form, field) {
  listEl.replaceChildren(h("li", { class: "muted" }, t("wifi.scanning")));
  await api("POST", "/api/wifi/scan");
  for (let i = 0; i < 20; i++) {
    await new Promise((r) => setTimeout(r, 1000));
    const r = await api("GET", "/api/wifi/scan");
    if (!r.running) {
      r.networks.sort((a, b) => b.rssi - a.rssi);
      listEl.replaceChildren(...r.networks.map((n) => h("li", {},
        h("button", { type: "button", class: "link", onclick: () => { form.elements[field].value = n.ssid; form.querySelector("input[type=password]").focus(); } },
          n.ssid), h("span", { class: "muted" }, `${n.secure ? "" : `${t("wifi.open")} · `}${n.rssi} dBm`))));
      return;
    }
  }
}

function netRows(n) {
  return [
    n.connected ? ["sys.ssid", n.ssid] : ["sys.ssid", t("status.disconnected")],
    n.connected ? ["sys.bssid", `${n.bssid} · ${t("sys.channel")} ${n.channel}`] : null,
    n.connected ? ["sys.rssi", `${n.rssi} dBm`] : null,
    n.connected ? ["sys.ip", `${n.ip} / ${n.subnet}`] : null,
    n.connected ? ["sys.gateway", n.gateway] : null,
    n.connected ? ["sys.dns", [n.dns, n.dns2].filter(Boolean).join(", ")] : null,
    ["wifi.mac", n.mac], ["sys.hostname", `${n.hostname}.local`],
    n.ap ? ["sys.apActive", t("common.yes")] : null,
    ["sys.time", n.timeValid ? `${fmtTime(n.time)} (${n.tz})` : t("sys.timeNotSynced")],
    n.lastSync ? ["wifi.lastSync", fmtTime(n.lastSync)] : null,
  ].filter((r) => r && r[1] !== undefined && r[1] !== null);
}

function showIpMode() {
  const f = $("#wifi-form");
  $("#wifi-static").hidden = f.elements.ipMode.value !== "static";
}

async function loadWifi() {
  const w = await api("GET", "/api/wifi");
  const f = $("#wifi-form");
  $("#wifi-current").replaceChildren(h("h2", {}, t("wifi.current")),
    ...(w.net.staticFallback ? [h("p", { class: "warn" }, t("wifi.fallback"))] : []),
    h("dl", {}, ...netRows(w.net).flatMap(([k, v]) => [h("dt", {}, t(k)), h("dd", {}, String(v))])));
  f.elements.ssid.value = w.ssid;
  f.elements.hostname.value = w.hostname;
  f.elements.password.value = "";
  f.elements.ipMode.value = w.ipStatic ? "static" : "dhcp";
  for (const k of ["ip", "mask", "gateway", "dns1", "dns2"]) f.elements[k].value = w[k] || "";
  // DHCP: offer the current values as a starting point for a fixed address
  if (!w.ipStatic && w.net.connected) {
    if (!w.ip) f.elements.ip.value = w.net.ip;
    if (!w.mask) f.elements.mask.value = w.net.subnet;
    if (!w.gateway) f.elements.gateway.value = w.net.gateway;
  }
  ["ntp1", "ntp2", "ntp3"].forEach((k, i) => { f.elements[k].value = w.ntp[i] || ""; });
  showIpMode();
}

// ------------------------------------------------------------------ scale
async function loadScale(keepForm = false) {
  const s = await api("GET", "/api/scale");
  const f = $("#scale-form");
  if (!keepForm) {
    f.elements.mac.value = s.mac;
    f.elements.epoch.value = s.epoch;
    f.elements.backfillDays.value = s.backfillDays;
    const b = $("#bp-form");
    b.elements.mac.value = s.bp.mac;
    for (const k of ["person1", "person2"]) {
      b.elements[k].replaceChildren(h("option", { value: "0" }, t("bp.ignore")),
        ...s.persons.map((n, i) => h("option", { value: String(i + 1) }, `${i + 1}${n ? ` – ${n}` : ""}`)));
      b.elements[k].value = String(s.bp[k]);
    }
  }
  $("#bp-info").textContent = `${t("status.lastContact")}: ${fmtTime(s.bp.lastContact)}${s.bp.battery !== undefined ? ` · ${t("status.battery")}: ${s.bp.battery} %` : ""}`;
  $("#scale-info").textContent = `${t("status.lastContact")}: ${fmtTime(s.lastContact)} · ${t("scale.detected")}: ${s.detectedEpoch} · ${t("status.state")}: ${t(`ble.${s.state}`)}`;
  const list = $("#scale-devices");
  const devs = s.devices.sort((a, b) => ((b.bs44x || b.bp) - (a.bs44x || a.bp)) || (b.rssi - a.rssi));
  if (s.discovery) list.replaceChildren(h("li", { class: "muted" }, t("scale.searching")), ...devs.map(deviceItem));
  else list.replaceChildren(...(devs.length ? devs.map(deviceItem) : [h("li", { class: "muted" }, t("scale.none"))]));
  return s.discovery;
}

const openDevices = new Set();  // keep expanded details open while the list refreshes

function deviceItem(d) {
  const info = self.BTINFO ? BTINFO.describe(d) : { services: [], manufacturer: [], serviceData: [], names: [] };
  const label = d.name || info.vendor || "";
  const details = h("details", { class: "dev", open: openDevices.has(d.addr) },
    h("summary", {},
      h("span", {}, `${d.addr}${label ? ` – ${label}` : ""}${d.bs44x ? ` – ${t("scale.isScale")}` : d.bp ? ` – ${t("bp.isBp")}` : ""}`),
      h("span", { class: "muted" }, `${d.rssi} dBm`),
      h("button", { type: "button", class: "secondary small", onclick: (e) => {
        e.preventDefault();
        const form = $(d.bp ? "#bp-form" : "#scale-form");
        form.elements.mac.value = d.addr;
        form.scrollIntoView({ behavior: "smooth", block: "nearest" });
      } }, t("scale.use"))),
    deviceDetails(d, info));
  details.addEventListener("toggle", () => { if (details.open) openDevices.add(d.addr); else openDevices.delete(d.addr); });
  return h("li", { class: d.bs44x || d.bp ? "hl" : "" }, details);
}

function deviceDetails(d, info) {
  const rows = [];
  const row = (k, ...v) => rows.push(h("dt", {}, t(k)), h("dd", {}, ...v));
  const named = (x, prefix = "0x") => `${prefix}${x.uuid || x.id}${x.name ? ` ${x.name}` : ""}`;
  row("dev.addrType", t(`dev.addr.${info.addrKind}`));
  if (info.addrKind === "public") {
    row("dev.ouiVendor", info.ouiVendor || t("dev.unknown"), " ",
      h("a", { href: BTINFO.lookupUrl(d.addr), target: "_blank", rel: "noopener noreferrer", title: t("dev.lookupHint") }, t("dev.lookup")));
  }
  if (info.manufacturer.length) row("dev.manufacturer", ...info.manufacturer.map((m) => h("div", {}, `${named(m)}${m.hex ? ` · ${m.hex}` : ""}`)));
  if (info.names.length) row("dev.name", info.names.join(" / "));
  if (info.appearance) row("dev.appearance", info.appearance.category || `0x${info.appearance.value.toString(16)}`);
  if (info.services.length) row("dev.services", ...info.services.map((s) => h("div", {}, named(s))));
  if (info.serviceData.length) row("dev.serviceData", ...info.serviceData.map((s) => h("div", {}, `${named(s)} · ${s.hex}`)));
  if (info.txPower !== null) row("dev.txPower", `${info.txPower} dBm`);
  row("dev.connectable", d.advType <= 1 ? t("dev.yes") : d.advType <= 3 ? t("dev.no") : "–");
  row("dev.packets", `${d.packets} · ${t("dev.lastSeen")} ${d.age} s`);
  row("dev.raw", h("code", {}, d.adv || "–"), ...(d.sr ? [h("br"), h("code", {}, `${t("dev.scanResponse")}: ${d.sr}`)] : []));
  return h("dl", { class: "kv dev-details" }, ...rows);
}

// ------------------------------------------------------------------ runalyze
const tokenText = (p) => ({ valid: t("runalyze.valid"), invalid: t("runalyze.invalid"), error: t("runalyze.errorState"),
  noRead: t("runalyze.noRead"), noWrite: t("runalyze.noWrite") }[p.tokenState] || t("runalyze.unknown"));

function personCard(p) {
  const form = h("form", { class: "card person" },
    h("h2", {}, `${t("runalyze.person")} ${p.id}`),
    h("label", { class: "check" }, h("input", { type: "checkbox", name: "enabled", checked: p.enabled }), ` ${t("runalyze.enabled")}`),
    h("label", {}, h("span", {}, t("runalyze.name")), h("input", { name: "name", value: p.name, maxlength: 23 })),
    h("label", {}, h("span", {}, t("runalyze.token")),
      h("input", { type: "password", name: "token", autocomplete: "off", maxlength: 150,
        placeholder: p.hasToken ? t("runalyze.tokenStored") : t("runalyze.tokenNone") })),
    h("p", { class: `muted token-${p.tokenState}` }, p.hasToken
      ? `${tokenText(p)}${p.tokenMessage ? ` – ${p.tokenMessage}` : ""}${p.tokenChecked ? ` (${fmtTime(p.tokenChecked)})` : ""}`
      : t("runalyze.tokenNone")),
    p.bpForbidden && h("p", { class: "warn" }, t("bp.forbidden")),
    h("div", { class: "row" },
      h("button", { type: "submit" }, t("common.save")),
      p.hasToken && h("button", { type: "button", class: "secondary", onclick: () => checkToken(p.id) }, t("runalyze.check")),
      p.hasToken && h("button", { type: "button", class: "secondary", onclick: () => testUpload(p.id) }, t("runalyze.test")),
      p.hasToken && h("button", { type: "button", class: "link danger", onclick: () => savePerson(p.id, { clearToken: true }) }, t("runalyze.removeToken"))));
  form.addEventListener("submit", (e) => {
    e.preventDefault();
    const data = { name: form.elements.name.value, enabled: form.elements.enabled.checked };
    if (form.elements.token.value) data.token = form.elements.token.value.trim();
    savePerson(p.id, data);
  });
  return form;
}

async function loadPersons() {
  const r = await api("GET", "/api/persons");
  $("#persons").replaceChildren(...r.persons.map(personCard));
}

async function savePerson(id, data) {
  try { await api("POST", "/api/persons", { id, ...data }); toast(t("common.saved")); loadPersons(); }
  catch (e) { toast(`${t("common.error")}: ${e.message}`, true); }
}

async function checkToken(id) {
  try {
    await api("POST", "/api/persons/check", { id });
    toast(t("runalyze.queuedCheck"));
    setTimeout(loadPersons, 4000);
    setTimeout(loadPersons, 10000);
  } catch (e) { toast(`${t("common.error")}: ${e.message}`, true); }
}

async function testUpload(id) {
  const w = await dialog(t("runalyze.testConfirm"), { input: true, value: "70.0", type: "number" });
  if (w === null) return;
  try {
    await api("POST", "/api/persons/test", { id, weight: parseFloat(w), confirm: true });
    toast(t("runalyze.queuedTest"));
    setTimeout(loadPersons, 5000);
  } catch (e) { toast(`${t("common.error")}: ${e.message}`, true); }
}

// ------------------------------------------------------------------ system
const TZ = [
  ["Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"], ["Europe/Vienna", "CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Europe/Zurich", "CET-1CEST,M3.5.0,M10.5.0/3"], ["Europe/Amsterdam", "CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Europe/Paris", "CET-1CEST,M3.5.0,M10.5.0/3"], ["Europe/Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Europe/Rome", "CET-1CEST,M3.5.0,M10.5.0/3"], ["Europe/Warsaw", "CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"], ["Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"],
  ["Europe/Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"], ["Europe/Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["America/New_York", "EST5EDT,M3.2.0,M11.1.0"], ["America/Chicago", "CST6CDT,M3.2.0,M11.1.0"],
  ["America/Denver", "MST7MDT,M3.2.0,M11.1.0"], ["America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"],
  ["Australia/Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"], ["Asia/Tokyo", "JST-9"], ["UTC", "UTC0"],
];

async function loadSystem() {
  const s = await api("GET", "/api/system");
  const f = $("#system-form");
  const sel = f.elements.tz;
  sel.replaceChildren(...TZ.map(([n]) => h("option", { value: n }, n)), h("option", { value: "custom" }, t("system.tzCustom")));
  const known = TZ.find(([n, p]) => n === s.tzName && p === s.tzPosix);
  sel.value = known ? s.tzName : "custom";
  f.elements.tzPosix.value = s.tzPosix;
  $("#tz-custom-label").hidden = sel.value !== "custom";
  f.elements.logLevel.value = String(s.logLevel);
  const o = s.ota;
  $("#system-info").replaceChildren(h("h2", {}, t("status.firmware")), h("dl", {},
    h("dt", {}, t("status.firmware")), h("dd", {}, s.version),
    h("dt", {}, t("system.build")), h("dd", {}, s.build),
    h("dt", {}, t("system.chip")), h("dd", {}, `${s.chip} (${s.env})`),
    h("dt", {}, t("system.partition")), h("dd", {}, `${o.running} → ${o.next} (max. ${Math.round(o.maxSize / 1024)} KB)`)),
    ...[o.pendingVerify && h("p", { class: "warn" }, t("ota.pending")),
      o.rolledBack && h("p", { class: "err" }, t("ota.rolledBack"))].filter(Boolean));
  renderSystemDetails(s);
  await loadUpdate();
}

const kb = (b) => `${Math.round(b / 1024)} KB`;

function crashReport(c) {
  if (!c) return [h("h3", {}, t("crash.title")), h("p", {}, t("crash.none"))];
  return [h("h3", {}, t("crash.title")), h("dl", {},
    h("dt", {}, t("crash.time")), h("dd", {}, c.time ? fmtTime(c.time) : t("crash.unknown")),
    h("dt", {}, t("status.firmware")), h("dd", {}, c.version ? `${c.version} (${c.build})` : t("crash.unknown")),
    h("dt", {}, t("crash.task")), h("dd", {}, c.task || t("crash.unknown"))),
  h("p", {}, h("a", { class: "button secondary", href: "/api/coredump", download: "" }, `${t("crash.download")} (${kb(c.size)})`)),
  h("p", { class: "muted small" }, t("crash.hint"))];
}

function renderSystemDetails(s) {
  const sec = (title, rows) => [h("h3", {}, t(title)), h("dl", {}, ...rows.filter((r) => r && r[1] !== undefined && r[1] !== null)
    .flatMap(([k, v]) => [h("dt", {}, t(k)), h("dd", {}, String(v))]))];
  const { hw = {}, sw = {}, mem = {}, storage: st = {} } = s;
  $("#system-details").replaceChildren(h("h2", {}, t("sys.details")),
    ...sec("sys.hw", [
      ["sys.model", `${hw.model} rev ${hw.revision}`], ["sys.cpu", `${hw.cores} × ${hw.cpuMHz} MHz`], ["sys.flash", `${hw.flashKB / 1024} MB @ ${hw.flashMHz} MHz`],
      hw.psramKB ? ["sys.psram", `${hw.psramKB} KB`] : null,
      hw.tempC !== undefined ? ["sys.temp", `${hw.tempC.toFixed(1)} °C`] : null,
      ["sys.macWifi", hw.macWifi], ["sys.macAp", hw.macAp], ["sys.macBt", hw.macBt]]),
    ...sec("sys.sw", [
      ["sys.idf", sw.idf], ["sys.arduino", sw.arduino], ["sys.compiler", sw.compiler], ["sys.built", sw.built],
      ["sys.appSize", kb(sw.appKB * 1024)], ["sys.uptime", fmtDuration(sw.uptime)], ["sys.reset", sw.resetReason],
      ["sys.boots", sw.bootCount], ["sys.tasks", sw.tasks]]),
    ...sec("sys.mem", [
      ["sys.heap", `${kb(mem.free)} / ${kb(mem.total)}`], ["sys.heapMin", kb(mem.min)], ["sys.heapLargest", kb(mem.largest)],
      ["sys.fs", `${kb(st.fsUsed)} / ${kb(st.fsTotal)}`], ["sys.nvs", `${st.nvsUsed} / ${st.nvsTotal}`],
      ["sys.queue", `${st.queue} / 100`]]),
    ...crashReport(s.crash),
    h("p", { class: "muted small" }, t("sys.netMoved")));
}

let updTimer = null;
async function loadUpdate() {
  const u = await api("GET", "/api/update");
  const fill = (k, extra = {}) => t(k).replace(/\{(\w)\}/g, (_, x) => ({ v: u.latest, c: u.current, e: u.error, s: u.source, ...extra }[x] ?? ""));
  const pct = u.size ? Math.floor((u.done / u.size) * 100) : 0;
  const parts = [fill(`upd.${u.state}`, { p: pct }).replace(/\.$/, "")];
  if (u.lastCheck) parts.push(` · ${t("upd.lastCheck")} ${fmtTime(u.lastCheck)}`);
  const status = $("#upd-status");
  status.className = u.state === "error" ? "err" : u.state === "available" ? "warn" : "";
  status.replaceChildren(parts.join(""), ...(u.notesUrl && u.latest ? [" ", h("a", { href: u.notesUrl, target: "_blank", rel: "noopener noreferrer" }, t("upd.notes"))] : []),
    ...(u.failedVersion ? [h("br"), h("span", { class: "muted" }, fill("upd.failed", { v: u.failedVersion }))] : []));
  const bar = $("#upd-progress");
  bar.hidden = u.state !== "downloading";
  bar.value = pct;
  const inst = $("#upd-install");
  inst.hidden = !u.installable;
  inst.textContent = fill("upd.install");
  $("#upd-check").disabled = ["checking", "downloading", "installed"].includes(u.state);
  $("#upd-daily").checked = u.updateCheck || u.autoUpdate;
  $("#upd-daily").disabled = u.autoUpdate; // automatic installs need the daily check
  $("#upd-auto-hint").hidden = !u.autoUpdate;
  $("#upd-auto").checked = u.autoUpdate;
  const repo = u.source.replace(/\/releases\/.*$/, "");
  const [before, after] = t("upd.source").split("{s}");
  $("#upd-source").replaceChildren(before,
    /^https:\/\//.test(repo) ? h("a", { href: repo, target: "_blank", rel: "noopener noreferrer" }, repo.replace(/^https:\/\//, "")) : repo, after);
  const active = ["checking", "downloading", "installed"].includes(u.state);
  clearTimeout(updTimer);
  if (u.state === "installed") updTimer = setTimeout(() => location.reload(), 20000);
  else if (active && location.hash === "#system") updTimer = setTimeout(() => loadUpdate().catch(() => {}), 1000);
  return u;
}

function uploadFirmware(file) {
  const bar = $("#ota-progress");
  bar.hidden = false;
  bar.value = 0;
  const xhr = new XMLHttpRequest();
  xhr.open("POST", "/api/ota");
  xhr.setRequestHeader("X-SB32", "1");
  xhr.upload.onprogress = (e) => { if (e.lengthComputable) bar.value = (e.loaded / e.total) * 100; };
  xhr.onload = () => {
    let msg = "";
    try { msg = JSON.parse(xhr.responseText).error || ""; } catch (_) { /* ignore */ }
    if (xhr.status === 200) {
      toast(t("ota.done"));
      setTimeout(() => location.reload(), 15000);
    } else {
      toast(`${t("ota.failed")}: ${msg || xhr.status}`, true);
      bar.hidden = true;
    }
  };
  xhr.onerror = () => { toast(t("ota.failed"), true); bar.hidden = true; };
  const fd = new FormData();
  fd.append("firmware", file, file.name);
  xhr.send(fd);
}

// ------------------------------------------------------------------ log
let es = null;
function startLog() {
  if (es) return;
  const view = $("#log-view");
  es = new EventSource("/api/events");
  es.addEventListener("log", (e) => {
    view.append(e.data.endsWith("\n") ? e.data : `${e.data}\n`);
    if (view.textContent.length > 200000) view.textContent = view.textContent.slice(-150000);
    if ($("#log-follow").checked) view.scrollTop = view.scrollHeight;
  });
  es.onopen = () => { $("#log-state").textContent = t("log.connected"); };
  es.onerror = () => { $("#log-state").textContent = t("log.disconnected"); };
}
function stopLog() { if (es) { es.close(); es = null; } }

// ------------------------------------------------------------------ page loaders
// ------------------------------------------------------------------ power saving
const SLOTS = 96;
const DAYS = ["mo", "tu", "we", "th", "fr", "sa", "su"];
let sched = new Uint8Array(84);
const slotGet = (d, s) => (sched[(d * SLOTS + s) >> 3] >> ((d * SLOTS + s) & 7)) & 1;
function slotSet(d, s, v) {
  const i = d * SLOTS + s;
  if (v) sched[i >> 3] |= 1 << (i & 7); else sched[i >> 3] &= ~(1 << (i & 7));
}
const toHexStr = (a) => Array.from(a, (b) => b.toString(16).padStart(2, "0")).join("");
const fromHexStr = (s) => Uint8Array.from(s.match(/../g) || [], (x) => parseInt(x, 16));
const slotTime = (s) => `${String(Math.floor(s / 4)).padStart(2, "0")}:${String((s % 4) * 15).padStart(2, "0")}`;

const slotOfTime = (v) => { const [hh, mm] = (v || "0:0").split(":").map(Number); return Math.round((hh * 60 + mm) / 15) % SLOTS; };
const daySlots = (d) => Array.from({ length: SLOTS }, (_, s) => slotGet(d, s));

// awake runs of a day as [start, end) slot pairs
function dayRuns(d) {
  const runs = [];
  for (let s = 0; s < SLOTS; s++) {
    if (!slotGet(d, s)) continue;
    const st = s;
    while (s < SLOTS && slotGet(d, s)) s++;
    runs.push([st, s]);
  }
  return runs;
}

function renderRow(d) {
  const track = $(`#sched .sched-track[data-d="${d}"]`);
  if (!track) return;
  track.replaceChildren(...dayRuns(d).map(([a, b]) =>
    h("div", { class: "sched-run", style: `left:${(a / SLOTS) * 100}%;width:${((b - a) / SLOTS) * 100}%` })));
}

function renderReach() {
  const f = $("#power-form").elements;
  const anyRest = sched.some((b) => b !== 0xff), anyAwake = sched.some(Boolean);
  const el = $("#sched-reach");
  el.hidden = !f.scheduleEnabled.checked || !anyRest;
  el.textContent = t("power.reach").replace("{when}", anyAwake ? t("power.reachNext") : "").replace("{h}", f.wakeEvery.value || "6");
}

function renderSummary() {
  // group days with the same plan: "Mo–Fr: 06:00–08:00, 17:00–23:00"
  const text = DAYS.map((_, d) => {
    const runs = dayRuns(d);
    if (!runs.length) return t("power.noneDay");
    if (runs.length === 1 && runs[0][0] === 0 && runs[0][1] === SLOTS) return t("power.allDay");
    return runs.map(([a, b]) => `${slotTime(a)}–${b === SLOTS ? "24:00" : slotTime(b)}`).join(", ");
  });
  const items = [];
  for (let d = 0; d < 7;) {
    let e = d;
    while (e + 1 < 7 && text[e + 1] === text[d]) e++;
    const days = e === d ? t(`day.${DAYS[d]}`) : `${t(`day.${DAYS[d]}`)}${e === d + 1 ? ", " : "–"}${t(`day.${DAYS[e]}`)}`;
    items.push(h("li", {}, h("strong", {}, days), ": ", text[d]));
    d = e + 1;
  }
  $("#sched-summary").replaceChildren(...items);
  renderReach();
}

function renderSchedule() {
  const axis = [h("div")];
  const ticks = h("div", { class: "sched-axis" });
  for (let hr = 0; hr <= 24; hr += 3)
    ticks.append(h("span", { class: hr % 6 ? "minor" : "", style: `left:${(hr / 24) * 100}%` }, String(hr)));
  axis.push(ticks);
  const rows = DAYS.flatMap((d, di) => [
    h("button", { type: "button", class: "sched-day", "data-day": di, title: t("power.toggleDay") }, t(`day.${d}`)),
    h("div", { class: "sched-track", "data-d": di }),
  ]);
  $("#sched").replaceChildren(...axis, ...rows);
  DAYS.forEach((_, d) => renderRow(d));
  renderSummary();
}

function wireSchedule() {
  const grid = $("#sched");
  let paint = null, last = -1, track = null;
  const slotAt = (tr, x) => { const r = tr.getBoundingClientRect(); return Math.min(SLOTS - 1, Math.max(0, Math.floor(((x - r.left) / r.width) * SLOTS))); };
  const hover = (tr, x) => { $("#sched-hover").textContent = `${t(`day.${DAYS[+tr.dataset.d]}`)} ${slotTime(slotAt(tr, x))}–${slotTime((slotAt(tr, x) + 1) % SLOTS)}`; };
  grid.addEventListener("pointerdown", (e) => {
    const tr = e.target.closest(".sched-track");
    if (tr) {
      track = tr; last = slotAt(tr, e.clientX);
      paint = slotGet(+tr.dataset.d, last) ? 0 : 1;
      slotSet(+tr.dataset.d, last, paint);
      renderRow(+tr.dataset.d);
      tr.setPointerCapture(e.pointerId);
      e.preventDefault();
      return;
    }
    const day = e.target.closest(".sched-day");
    if (day) {
      const d = +day.dataset.day, v = daySlots(d).every(Boolean) ? 0 : 1;
      for (let s = 0; s < SLOTS; s++) slotSet(d, s, v);
      renderRow(d); renderSummary();
    }
  });
  grid.addEventListener("pointermove", (e) => {
    const tr = track || e.target.closest(".sched-track");
    if (tr) hover(tr, e.clientX);
    if (paint === null || !track) return;
    const s = slotAt(track, e.clientX), d = +track.dataset.d;
    for (let i = Math.min(s, last); i <= Math.max(s, last); i++) slotSet(d, i, paint);  // no gaps on fast moves
    last = s;
    renderRow(d);
  });
  grid.addEventListener("pointerleave", () => { if (paint === null) $("#sched-hover").textContent = ""; });
  const end = () => { if (paint !== null) renderSummary(); paint = null; track = null; };
  grid.addEventListener("pointerup", end);
  grid.addEventListener("pointercancel", end);

  // exact input: days + from/to; "to" before "from" runs over midnight into the next day
  const picked = new Set([0, 1, 2, 3, 4, 5, 6]);
  $("#sched-days").replaceChildren(...DAYS.map((d, di) => h("button", { type: "button", class: "chip on", "data-day": di,
    onclick: (e) => { picked.has(di) ? picked.delete(di) : picked.add(di); e.currentTarget.classList.toggle("on", picked.has(di)); } }, t(`day.${d}`))));
  $("#sched-apply").addEventListener("click", () => {
    if (!picked.size) { toast(t("power.pickDay"), true); return; }
    const from = slotOfTime($("#sched-from").value), to = slotOfTime($("#sched-to").value), v = +$("#sched-what").value;
    const len = to > from ? to - from : SLOTS - from + to;  // from == to: whole day
    for (const d of picked)
      for (let i = 0; i < len; i++) { const s = from + i; slotSet((d + Math.floor(s / SLOTS)) % 7, s % SLOTS, v); }
    renderSchedule();
  });

  const presets = {
    always: () => sched.fill(0xff),
    night: () => { sched.fill(0xff); DAYS.forEach((_, d) => { for (let s = 0; s < SLOTS; s++) if (s < 24 || s >= 92) slotSet(d, s, 0); }); },
    contact: () => sched.fill(0),
  };
  $("#sched-presets").replaceChildren(...Object.entries(presets).map(([k, fn]) =>
    h("button", { type: "button", class: "secondary small", onclick: () => { fn(); renderSchedule(); } }, t(`power.preset.${k}`))));
  const en = $("#power-form").elements.scheduleEnabled;
  en.addEventListener("change", () => { $("#sched-block").classList.toggle("off", !en.checked); renderReach(); });
  $("#power-form").elements.wakeEvery.addEventListener("input", renderReach);
}

function fmtIn(s) {
  if (!s) return "–";
  return s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor((s % 3600) / 60)} min` : s >= 60 ? `${Math.floor(s / 60)} min` : `${s} s`;
}

function powerRows(st, cfg = {}) {
  return [
    [t("power.wifiState"), st.wifiOn ? t("power.on") : t("power.off"), st.wifiOn ? "ok" : ""],
    st.wifiGrace > 0 && [t("power.grace"), fmtIn(st.wifiGrace)],
    [t("power.wake"), t(`power.wake.${st.wake}`)],
    cfg.scheduleEnabled !== false && st.scheduleActive && [t("power.slot"), st.slotAwake ? t("power.awake") : t("power.asleep")],
    st.sleepIn > 0 && [t("power.sleepIn"), fmtIn(st.sleepIn)],
    !st.slotAwake && st.hold && [t("power.hold"), t(`power.hold.${st.hold}`), "warn"],
    !st.slotAwake && st.nextWakeIn > 0 && [t("power.nextWake"), fmtIn(st.nextWakeIn)],
    st.pinActive && [t("power.pin"), t("power.contactClosed"), "warn"],
  ];
}

async function loadPower() {
  const p = await api("GET", "/api/power");
  const f = $("#power-form");
  f.elements.scheduleEnabled.checked = p.scheduleEnabled;
  $("#sched-block").classList.toggle("off", !p.scheduleEnabled);
  f.elements.wifiOff.checked = p.wifiOff;
  sched = fromHexStr(p.schedule);
  if (sched.length !== 84) sched = new Uint8Array(84).fill(0xff);
  renderSchedule();
  f.elements.wakePin.replaceChildren(h("option", { value: "-1" }, t("power.noPin")),
    ...p.wakePins.map((n) => h("option", { value: String(n) }, `GPIO ${n}`)));
  f.elements.wakePin.value = String(p.wakePin);
  f.elements.wakeHigh.value = String(p.wakeHigh);
  f.elements.wakeAwake.value = p.wakeAwake;
  f.elements.wakeEvery.value = p.wakeEvery ?? 6;
  renderReach();
  f.elements.ledMode.value = p.ledMode;
  f.elements.ledPin.value = p.ledPin;
  f.elements.ledType.value = p.ledType;
  f.elements.ledActiveLow.checked = p.ledActiveLow;
  $("#power-status").replaceChildren(h("h2", {}, t("power.state")),
    h("dl", {}, powerRows(p.status, p).filter(Boolean).map(([k, v, cls]) => [h("dt", {}, k), h("dd", { class: cls }, v)])));
}

async function savePower(e) {
  e.preventDefault();
  const f = e.target.elements;
  const body = {
    scheduleEnabled: f.scheduleEnabled.checked, schedule: toHexStr(sched), wifiOff: f.wifiOff.checked,
    wakePin: +f.wakePin.value, wakeHigh: f.wakeHigh.value === "true", wakeAwake: +f.wakeAwake.value, wakeEvery: +f.wakeEvery.value,
    ledMode: f.ledMode.value, ledPin: +f.ledPin.value, ledType: f.ledType.value, ledActiveLow: f.ledActiveLow.checked,
  };
  if (body.scheduleEnabled && !sched.some(Boolean)) {
    if (!(await dialog(t("power.contactOnly").replace("{h}", body.wakeEvery)))) return;
  }
  try {
    await api("POST", "/api/power", body);
    toast(t("common.saved"));
    loadPower().catch(() => {});
  } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
}

// ------------------------------------------------------------------ MQTT & API
let mqttTimer = null;
async function loadMqtt(keepForm = false) {
  const m = await api("GET", "/api/mqtt");
  const f = $("#mqtt-form");
  if (!keepForm) {
    for (const k of ["host", "port", "user", "topic", "discoveryPrefix"]) f.elements[k].value = m[k];
    for (const k of ["enabled", "tls", "customCa", "discovery"]) f.elements[k].checked = m[k];
    f.elements.password.value = "";
    f.elements.password.placeholder = m.hasPassword ? t("mqtt.passwordKeep") : "";
    f.elements.clearPassword.checked = false;
    f.elements.clearPassword.parentElement.hidden = !m.hasPassword;
    $("#mqtt-ca").value = "";
    $("#api-new").hidden = true;  // a new key is shown only right after creating it
    $("#api-key").textContent = "";
  }
  $("#mqtt-ca-state").textContent = m.hasCa ? t("mqtt.caStored") : t("mqtt.caNone");
  $("#mqtt-ca-remove").hidden = !m.hasCa;
  mqttVisibility();
  const s = m.status;
  const el = $("#mqtt-status");
  let txt, cls = "";
  if (!m.enabled) txt = t("mqtt.off");
  else if (s.testRunning) txt = t("mqtt.testing");
  else if (s.testResult === 1) { txt = t("mqtt.testOk"); cls = "ok"; }
  else if (s.lastError) { txt = `${t("common.error")}: ${s.lastError}`; cls = "err"; }
  else if (s.persistent) { txt = s.connected ? t("mqtt.connected") : t("mqtt.disconnected"); cls = s.connected ? "ok" : "warn"; }
  else txt = t("mqtt.onDemand");
  if (m.enabled && s.lastPublish) txt += ` · ${t("mqtt.lastPublish")} ${fmtTime(s.lastPublish)}`;
  el.textContent = txt;
  el.className = cls;
  const b = m.topic || "scalebridge32";
  $("#mqtt-topics").textContent = `${t("mqtt.topics")}: ${b}/state · ${b}/person/<1–8> · ${b}/measurement${m.tls ? "" : ` · ${b}/availability`}`;
  clearTimeout(mqttTimer);
  if (s.testRunning && location.hash === "#mqtt") mqttTimer = setTimeout(() => loadMqtt(true).catch(() => {}), 1500);
  const k = await api("GET", "/api/apikey");
  $("#api-state").textContent = k.exists ? t("api.exists") : t("api.none");
  $("#api-create").textContent = k.exists ? t("api.renew") : t("api.create");
  $("#api-revoke").hidden = !k.exists;
  const host = `${location.protocol}//${location.host}`;
  $("#api-examples").textContent = [
    `curl -H "Authorization: Bearer <KEY>" ${host}/api/v1/status`,
    `curl -H "Authorization: Bearer <KEY>" ${host}/api/v1/measurements`,
    `curl -X POST -H "Authorization: Bearer <KEY>" ${host}/api/v1/upload`,
    `curl -X POST -H "Authorization: Bearer <KEY>" ${host}/api/v1/reboot`,
  ].join("\n");
}

function mqttVisibility() {
  const f = $("#mqtt-form").elements;
  $("#mqtt-tls-opts").hidden = !f.tls.checked;
  $("#mqtt-ca-box").hidden = !f.customCa.checked;
  f.discoveryPrefix.parentElement.hidden = !f.discovery.checked;
}

const loaders = {
  status: () => { loadStatus().catch(() => {}); timer = setInterval(() => loadStatus().catch(() => {}), 5000); },
  wifi: () => loadWifi().catch(() => {}),
  scale: () => loadScale().catch(() => {}),
  runalyze: () => loadPersons().catch(() => {}),
  power: () => loadPower().catch(() => {}),
  mqtt: () => loadMqtt().catch(() => {}),
  system: () => loadSystem().catch(() => {}),
  log: () => { $("#log-view").textContent = ""; startLog(); },
};

// ------------------------------------------------------------------ wiring
function wire() {
  $("#login-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    try {
      await api("POST", "/api/login", formData(e.target));
      e.target.reset();
      start();
    } catch (err) { toast(err.status === 429 ? t("login.locked") : t("login.wrong"), true); }
  });

  $("#logout").addEventListener("click", async () => { await api("POST", "/api/logout").catch(() => {}); showLogin(); });

  $("#setup-scan").addEventListener("click", () => scanWifi($("#setup-networks"), $("#setup-form"), "ssid").catch(() => {}));
  $("#setup-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const d = formData(e.target);
    if (d.password !== d.password2) { toast(t("setup.mismatch"), true); return; }
    try {
      await api("POST", "/api/setup", { password: d.password, ssid: d.ssid, wifiPassword: d.wifiPassword });
      e.target.hidden = true;
      const s = await api("GET", "/api/session");
      const url = `http://${s.hostname}.local/`;
      $("#setup-link").href = url;
      $("#setup-link").textContent = url;
      $("#setup-done").hidden = false;
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });

  $("#wifi-scan").addEventListener("click", () => scanWifi($("#wifi-networks"), $("#wifi-form"), "ssid").catch(() => {}));
  $("#wifi-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const d = formData(e.target);
    const body = {
      ssid: d.ssid, hostname: d.hostname, ipStatic: d.ipMode === "static",
      ip: d.ip.trim(), mask: d.mask.trim(), gateway: d.gateway.trim(), dns1: d.dns1.trim(), dns2: d.dns2.trim(),
      ntp: [d.ntp1, d.ntp2, d.ntp3].map((s) => s.trim()),
    };
    if (d.password) body.password = d.password;
    try {
      await api("POST", "/api/wifi", body);
      // reached by IP and the IP changes: tell where the device will be
      const moved = body.ipStatic && body.ip && body.ip !== location.hostname && /^[0-9]/.test(location.hostname);
      toast(moved ? `${t("wifi.reconnect")} → http://${body.ip}/` : t("wifi.reconnect"));
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  document.querySelectorAll("#wifi-form input[name=ipMode]").forEach((r) => r.addEventListener("change", showIpMode));

  $("#scale-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const d = formData(e.target);
    try {
      await api("POST", "/api/scale", { mac: d.mac.trim().toLowerCase(), epoch: d.epoch, backfillDays: parseInt(d.backfillDays, 10) || 0 });
      toast(t("common.saved"));
      loadScale();
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#bp-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const d = formData(e.target);
    try {
      await api("POST", "/api/bp", { mac: d.mac.trim().toLowerCase(), person1: Number(d.person1), person2: Number(d.person2) });
      toast(t("common.saved"));
      loadScale();
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#scale-discover").addEventListener("click", async () => {
    try {
      await api("POST", "/api/scale/discover");
      clearInterval(timer);
      timer = setInterval(async () => {
        const running = await loadScale(true).catch(() => false);
        if (!running) { clearInterval(timer); timer = null; }
      }, 1500);
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });

  $("#system-form").elements.tz.addEventListener("change", (e) => {
    const custom = e.target.value === "custom";
    $("#tz-custom-label").hidden = !custom;
    const z = TZ.find(([n]) => n === e.target.value);
    if (z) $("#system-form").elements.tzPosix.value = z[1];
  });
  $("#system-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    const f = e.target;
    const name = f.elements.tz.value === "custom" ? "" : f.elements.tz.value;
    try {
      await api("POST", "/api/system", { tzName: name, tzPosix: f.elements.tzPosix.value.trim(), logLevel: parseInt(f.elements.logLevel.value, 10) });
      toast(t("common.saved"));
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#password-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    try { await api("POST", "/api/password", formData(e.target)); e.target.reset(); toast(t("common.saved")); showLogin(); }
    catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#ota-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const file = e.target.elements.firmware.files[0];
    if (file) uploadFirmware(file);
  });
  $("#export").addEventListener("click", async () => {
    const secrets = $("#export-secrets").checked;
    if (secrets && !(await dialog(t("system.exportSecretsConfirm")))) return;
    location.href = `/api/config/export${secrets ? "?secrets=1" : ""}`;
  });
  $("#import").addEventListener("change", async (e) => {
    const file = e.target.files[0];
    if (!file) return;
    try {
      const json = JSON.parse(await file.text());
      await api("POST", "/api/config/import", json);
      toast(t("system.imported"));
      loadSystem();
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
    e.target.value = "";
  });
  $("#upd-check").addEventListener("click", async () => {
    try {
      await api("POST", "/api/update/check");
      setTimeout(() => loadUpdate().catch(() => {}), 300);
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#upd-install").addEventListener("click", async () => {
    const u = await api("GET", "/api/update");
    if (!(await dialog(t("upd.confirm").replace("{v}", u.latest)))) return;
    try {
      await api("POST", "/api/update/install");
      setTimeout(() => loadUpdate().catch(() => {}), 300);
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  for (const [id, key] of [["#upd-daily", "updateCheck"], ["#upd-auto", "autoUpdate"]]) {
    $(id).addEventListener("change", async (e) => {
      try {
        await api("POST", "/api/system", { [key]: e.target.checked });
        toast(t("common.saved"));
        loadUpdate().catch(() => {});
      } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
    });
  }
  wireSchedule();
  $("#power-form").addEventListener("submit", savePower);
  const mf = $("#mqtt-form");
  for (const k of ["tls", "customCa", "discovery"]) mf.elements[k].addEventListener("change", mqttVisibility);
  mf.elements.tls.addEventListener("change", () => {
    const port = mf.elements.port;
    if (mf.elements.tls.checked && port.value === "1883") port.value = "8883";
    if (!mf.elements.tls.checked && port.value === "8883") port.value = "1883";
  });
  mf.addEventListener("submit", async (e) => {
    e.preventDefault();
    const f = e.target.elements;
    const body = { enabled: f.enabled.checked, host: f.host.value.trim(), port: +f.port.value, tls: f.tls.checked,
      customCa: f.customCa.checked, user: f.user.value, topic: f.topic.value.trim(), discovery: f.discovery.checked,
      discoveryPrefix: f.discoveryPrefix.value.trim(), clearPassword: f.clearPassword.checked };
    if (f.password.value) body.password = f.password.value;
    try {
      await api("POST", "/api/mqtt", body);
      toast(t("common.saved"));
      loadMqtt().catch(() => {});
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#mqtt-test").addEventListener("click", async () => {
    try {
      await api("POST", "/api/mqtt/test");
      setTimeout(() => loadMqtt(true).catch(() => {}), 500);
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#mqtt-ca-upload").addEventListener("click", async () => {
    try {
      await api("POST", "/api/mqtt/ca", { pem: $("#mqtt-ca").value.trim() });
      $("#mqtt-ca").value = "";
      toast(t("common.saved"));
      loadMqtt(true).catch(() => {});
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#mqtt-ca-remove").addEventListener("click", async () => {
    if (!(await dialog(t("mqtt.caRemoveConfirm")))) return;
    await api("POST", "/api/mqtt/ca", { remove: true }).catch((err) => toast(`${t("common.error")}: ${err.message}`, true));
    loadMqtt().catch(() => {});
  });
  $("#api-create").addEventListener("click", async () => {
    const k = await api("GET", "/api/apikey");
    if (k.exists && !(await dialog(t("api.renewConfirm")))) return;
    try {
      const r = await api("POST", "/api/apikey", { action: "create" });
      $("#api-key").textContent = r.key;
      $("#api-new").hidden = false;
      loadMqtt(true).catch(() => {});
    } catch (err) { toast(`${t("common.error")}: ${err.message}`, true); }
  });
  $("#api-revoke").addEventListener("click", async () => {
    if (!(await dialog(t("api.revokeConfirm")))) return;
    await api("POST", "/api/apikey", { action: "revoke" }).catch(() => {});
    $("#api-new").hidden = true;
    $("#api-key").textContent = "";
    loadMqtt(true).catch(() => {});
  });
  $("#reboot").addEventListener("click", async () => {
    if (!(await dialog(`${t("system.reboot")}?`))) return;
    await api("POST", "/api/reboot").catch(() => {});
    toast(t("system.rebooting"));
    setTimeout(() => location.reload(), 10000);
  });
  $("#factory-reset").addEventListener("click", async () => {
    const v = await dialog(t("system.factoryConfirm"), { input: true });
    if (v !== "RESET") return;
    await api("POST", "/api/factory-reset", { confirm: "RESET" }).catch(() => {});
    toast(t("system.rebooting"));
  });
  $("#log-clear").addEventListener("click", () => { $("#log-view").textContent = ""; });

  window.addEventListener("hashchange", () => { if (!$("#nav").hidden) route(); });
}

async function start() {
  const s = await api("GET", "/api/session");
  if (s.setup) {
    $("#nav").hidden = true;
    showPage("setup");
    return;
  }
  if (!s.authenticated) { showLogin(); return; }
  $("#nav").hidden = false;
  route();
}

applyI18n();
wire();
start().catch((e) => toast(e.message, true));
