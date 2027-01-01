#!/usr/bin/env node
// Development server for the web UI: serves ./web and a fake JSON API with
// sample data, so the UI can be developed and screenshotted without a board.
//   node scripts/ui_mock.js [port]        then open http://localhost:8080/
// Env: MOCK_SETUP=1 starts in first-time-setup mode. Login password: "password".
//      MOCK_FIRMWARE=1 serves the page exactly as the firmware does: the bundle from
//      src/web/generated/web_assets.h (build first) with its Content-Security-Policy.
"use strict";
const http = require("http");
const fs = require("fs");
const path = require("path");

const port = Number(process.argv[2] || 8080);
const webDir = path.join(__dirname, "..", "web");
const now = () => Math.floor(Date.now() / 1000);
let setup = process.env.MOCK_SETUP === "1";
let authed = false;

const persons = Array.from({ length: 8 }, (_, i) => ({
  id: i + 1, name: ["Anna", "Ben"][i] || `Person ${i + 1}`, enabled: i < 2, hasToken: i < 2,
  tokenState: i === 0 ? "valid" : i === 1 ? "invalid" : "unknown", tokenHttp: i === 0 ? 200 : i === 1 ? 401 : 0,
  tokenMessage: i === 1 ? "No valid token" : "", bpForbidden: false, tokenChecked: i < 2 ? now() - 3600 : 0, lastQueued: i < 2 ? now() - 86400 : 0,
}));

const recent = [
  { person: 1, name: "Anna", time: now() - 600, weight: 64.35, fat: 24.1, water: 55.2, muscle: 38.4, bone: 2.6, kcal: 1490, status: 1 },
  { person: 2, name: "Ben", time: now() - 3000, weight: 82.1, fat: 18.7, water: 60.3, muscle: 42.9, bone: 3.4, kcal: 1980, status: 0 },
  { person: 1, name: "Anna", time: now() - 90000, weight: 64.6, fat: 24.3, water: 55.0, muscle: 38.2, bone: 2.6, kcal: 1495, status: 1 },
  { person: 3, name: "Person 3", time: now() - 172800, weight: 23.4, status: 3 },
];

const recentBp = [
  { person: 1, name: "Anna", time: now() - 400, systolic: 118, diastolic: 76, pulse: 62, irregular: false, status: 1 },
  { person: 2, name: "Ben", time: now() - 2900, systolic: 134, diastolic: 87, pulse: 71, irregular: true, status: 0 },
];
const bp = { mac: "a4:c1:38:11:22:33", person1: 1, person2: 2, lastContact: now() - 390, battery: 80 };

const wifi = { ssid: "Heimnetz", hostname: "scalebridge32", ipStatic: false, ip: "", mask: "", gateway: "", dns1: "", dns2: "",
  ntp: ["pool.ntp.org", "time.cloudflare.com", "time.google.com"] };
const upd = { state: "upToDate", latest: "0.2.1", done: 0, error: "", updateCheck: true, autoUpdate: false };
const pw = { scheduleEnabled: true, wifiOff: true, wakePin: 4, wakeHigh: false, wakeAwake: 120, wakeEvery: 6, ledPin: 8, ledType: "plain",
  ledActiveLow: true, ledMode: "measurement",
  // Mon-Fri: awake 6:00-8:30 and 17:00-23:00, weekend 7:00-23:00
  schedule: (() => {
    const a = new Uint8Array(84);
    const set = (d, from, to) => { for (let s = from; s < to; s++) { const i = d * 96 + s; a[i >> 3] |= 1 << (i & 7); } };
    for (let d = 0; d < 5; d++) { set(d, 24, 34); set(d, 68, 92); }
    for (let d = 5; d < 7; d++) set(d, 28, 92);
    return Array.from(a, (b) => b.toString(16).padStart(2, "0")).join("");
  })() };
const powerStatus = () => ({ wake: "boot", scheduleActive: pw.scheduleEnabled, slotAwake: true, sleepIn: 4140, nextWakeIn: 0,
  wifiGrace: 212, hold: "", pinActive: false, wifiOn: true });
const mq = { enabled: true, host: "homeassistant.local", port: 1883, tls: false, customCa: false, hasCa: false, user: "scale",
  hasPassword: true, topic: "scalebridge32", discovery: true, discoveryPrefix: "homeassistant" };
let mqTest = 0;
let apiKey = false;
const log = [
  "08:12:01 I sys: ScaleBridge32 0.2.1 (7f41e3a) env=esp32c3",
  "08:12:01 I sys: chip=ESP32-C3 rev=4 cores=1 cpu=160MHz flash=4096KB reset=power-on",
  "08:12:03 I net: connected to 'Heimnetz', IP 192.168.1.57, RSSI -58 dBm",
  "08:12:04 I net: NTP time synchronised",
  "08:12:04 I ble: waiting for scale aa:bb:cc:11:22:33",
  "08:31:40 I ble: scale aa:bb:cc:11:22:33 seen (name '0202B6332211CCBBAA'), connecting",
  "08:31:41 I ble: time sync sent (epoch 2010)",
  "08:31:47 I ble: session ended (idle): 4 frames, 2 weight, 2 body, 0 duplicates, 6120 ms",
  "08:31:47 I main: measurement P1 2026-12-14 08:31:22: 64.35 kg fat 24.1% water 55.2% muscle 38.4% bone 2.6 kg 1490 kcal",
  "08:31:49 I runalyze: upload weight P1 1797489082: HTTP 201 (ok) ",
  "08:34:10 I ble: blood pressure monitor a4:c1:38:11:22:33 seen (name 'AOJ-35C'), connecting",
  "08:34:18 I ble: blood pressure session ended (idle): 1 frames, 1 records, 0 duplicates, 6210 ms",
  "08:34:18 I main: blood pressure P1 2026-12-14 08:33:58: 118/76 mmHg pulse 62",
  "08:34:20 I runalyze: upload blood pressure P1 1797489238: HTTP 201 (ok) ",
];

function json(res, code, obj) {
  res.writeHead(code, { "Content-Type": "application/json" });
  res.end(JSON.stringify(obj));
}

function body(req) {
  return new Promise((resolve) => {
    let b = "";
    req.on("data", (c) => { b += c; });
    req.on("end", () => { try { resolve(JSON.parse(b || "{}")); } catch (_) { resolve({}); } });
  });
}

const status = () => ({
  version: "0.2.1", build: "7f41e3a", env: "esp32c3", chip: "ESP32-C3", uptime: 273600 + 4380, resetReason: "power-on",
  heap: { free: 118432, min: 84120, largest: 61428 },
  wifi: { connected: true, ssid: "Heimnetz", rssi: -58, ip: "192.168.1.57", hostname: "scalebridge32", ap: false, apSsid: "ScaleBridge32-3A7F" },
  time: now(), timeValid: true,
  ble: { state: "scanning", scale: "aa:bb:cc:11:22:33", lastContact: now() - 600, bp: bp.mac, bpLastContact: bp.lastContact, bpBattery: bp.battery },
  upload: { queued: 1, capacity: 100, uploaded: 37, failed: 2, lastSuccess: now() - 590, lastHttp: 201, lastError: "", nextAttemptIn: 0, busy: false },
  recent, recentBp,
});

// the embedded page of the firmware build (MOCK_FIRMWARE=1)
const firmwarePage = (() => {
  if (process.env.MOCK_FIRMWARE !== "1") return null;
  const hdr = fs.readFileSync(path.join(__dirname, "..", "src/web/generated/web_assets.h"), "utf8");
  const entry = hdr.match(/\{"\/index\.html", "[^"]*", kAsset(\d+), sizeof\(kAsset\d+\), "[^{}]*?", "([^"]*)"\}/);
  const bytes = hdr.match(new RegExp(`kAsset${entry[1]}\\[\\] = \\{([^}]*)\\}`))[1].split(",").map(Number);
  return { html: require("zlib").gunzipSync(Buffer.from(bytes)), csp: entry[2] };
})();

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, "http://x");
  const p = url.pathname;
  if (p.startsWith("/api/")) {
    if (p === "/api/session") return json(res, 200, { authenticated: authed && !setup, setup, ap: setup, version: "0.2.1", hostname: "scalebridge32" });
    if (p === "/api/login") { const b = await body(req); authed = b.password === "password"; return json(res, authed ? 200 : 401, { ok: authed }); }
    if (p === "/api/logout") { authed = false; return json(res, 200, { ok: true }); }
    if (p === "/api/setup") { await body(req); setup = false; authed = true; return json(res, 200, { ok: true }); }
    if (p === "/api/wifi/scan") {
      if (req.method === "POST") return json(res, 200, { ok: true });
      return json(res, 200, { running: false, networks: [
        { ssid: "Heimnetz", rssi: -52, secure: true }, { ssid: "Heimnetz-Gast", rssi: -60, secure: true },
        { ssid: "FRITZ!Box 7590 XY", rssi: -77, secure: true }, { ssid: "Cafe", rssi: -85, secure: false }] });
    }
    if (!authed && !setup) return json(res, 401, { ok: false, error: "login required" });
    if (p === "/api/status") return json(res, 200, { ...status(), power: powerStatus(), mqtt: { enabled: mq.enabled, persistent: !mq.tls, connected: mq.enabled, lastError: "" } });
    if (p === "/api/power") {
      if (req.method === "POST") { Object.assign(pw, await body(req)); return json(res, 200, { ok: true }); }
      return json(res, 200, { ...pw, wakePins: [0, 1, 2, 3, 4, 5], status: powerStatus() });
    }
    if (p === "/api/mqtt") {
      if (req.method === "POST") {
        const b = await body(req);
        if (b.password) mq.hasPassword = true;
        if (b.clearPassword) mq.hasPassword = false;
        delete b.password; delete b.clearPassword;
        Object.assign(mq, b);
        return json(res, 200, { ok: true });
      }
      return json(res, 200, { ...mq, status: { connected: mq.enabled && !mq.tls, persistent: !mq.tls, published: 12, lastPublish: mq.enabled ? now() - 120 : 0,
        lastError: "", testRunning: mqTest > Date.now(), testResult: mqTest ? (mqTest > Date.now() ? -1 : 1) : -1 } });
    }
    if (p === "/api/mqtt/test") { await body(req); mqTest = Date.now() + 2500; return json(res, 200, { ok: true }); }
    if (p === "/api/mqtt/ca") { const b = await body(req); mq.hasCa = !b.remove; return json(res, 200, { ok: true }); }
    if (p === "/api/apikey") {
      if (req.method === "POST") {
        const b = await body(req);
        apiKey = b.action === "create";
        return json(res, 200, apiKey ? { ok: true, key: "sb32_3f9c2a71d04be85e6a1c9f0273b4d8e1" } : { ok: true });
      }
      return json(res, 200, { exists: apiKey });
    }
    if (p === "/api/bp") { Object.assign(bp, await body(req)); return json(res, 200, { ok: true }); }
    if (p === "/api/scale") {
      if (req.method === "POST") { await body(req); return json(res, 200, { ok: true }); }
      return json(res, 200, { mac: "aa:bb:cc:11:22:33", epoch: "auto", detectedEpoch: "2010", backfillDays: 7, lastContact: now() - 600,
        state: "scanning", discovery: false, bp, persons: persons.map((x) => x.name), devices: [
          { addr: "a4:c1:38:11:22:33", name: "AOJ-35C", rssi: -58, bs44x: false, bp: true, addrType: 0, advType: 0,
            packets: 9, age: 2, adv: "02010603031018", sr: "0809414f4a2d333543" },
          { addr: "aa:bb:cc:11:22:33", name: "0202B6332211CCBBAA", rssi: -61, bs44x: true, addrType: 0, advType: 0,
            packets: 23, age: 1, adv: "0201060303b278", sr: "130930323032423633333232313143434242414" + "1" },
          { addr: "5c:e9:1e:aa:bb:cc", name: "", rssi: -80, bs44x: false, addrType: 1, advType: 3, packets: 41, age: 0,
            adv: "1eff060001092022" + "00".repeat(24), sr: "" },
          { addr: "c4:7d:12:34:56:78", name: "GVH5075_1234", rssi: -77, bs44x: false, addrType: 1, advType: 0, packets: 12,
            age: 3, adv: "0201060d09475648353037355f31323334", sr: "03030f180aff88ec0001020304050607" }] });
    }
    if (p === "/api/persons") {
      if (req.method === "POST") { await body(req); return json(res, 200, { ok: true }); }
      return json(res, 200, { persons });
    }
    if (p === "/api/system") {
      if (req.method === "POST") {
        const b = await body(req);
        if (typeof b.updateCheck === "boolean") upd.updateCheck = b.updateCheck;
        if (typeof b.autoUpdate === "boolean") upd.autoUpdate = b.autoUpdate;
        return json(res, 200, { ok: true });
      }
      return json(res, 200, { tzName: "Europe/Berlin", tzPosix: "CET-1CEST,M3.5.0,M10.5.0/3", logLevel: 3, version: "0.2.1",
        build: "7f41e3a", env: "esp32c3", chip: "ESP32-C3", ota: { running: "app0", next: "app1", maxSize: 1966080, pendingVerify: false, rolledBack: false },
        updateCheck: upd.updateCheck, autoUpdate: upd.autoUpdate,
        hw: { model: "ESP32-C3", revision: 0.4, cores: 1, cpuMHz: 160, flashKB: 4096, flashMHz: 80, psramKB: 0, tempC: 41.3,
          macWifi: "aa:bb:cc:00:4a:80", macAp: "aa:bb:cc:00:4a:81", macBt: "aa:bb:cc:00:4a:82" },
        sw: { idf: "v5.5.1", arduino: "3.3.13", compiler: "14.2.0", built: "Dec 14 2026 15:20:11", appKB: 1666, bootCount: 23,
          uptime: 279180, resetReason: "software", tasks: 17, coredump: true },
        crash: { time: now() - 90000, version: "0.2.1", build: "7f41e3a", task: "loopTask", elfSha: "0123456789abcdef", size: 12420 },
        mem: { total: 274732, free: 58420, min: 46772, largest: 49140 },
        storage: { fsUsed: 12288, fsTotal: 131072, nvsUsed: 61, nvsTotal: 630, queue: 1 } });
    }
    if (p === "/api/coredump") {
      res.writeHead(200, { "Content-Type": "application/octet-stream", "Content-Disposition": 'attachment; filename="scalebridge32-crash-mock.bin"' });
      return res.end(Buffer.alloc(12420));
    }
    if (p === "/api/wifi") {
      if (req.method === "POST") { Object.assign(wifi, await body(req)); return json(res, 200, { ok: true }); }
      return json(res, 200, { ...wifi, net: { connected: true, ssid: "Heimnetz", bssid: "aa:bb:cc:dd:ee:01", channel: 6, rssi: -58,
        ip: "192.168.1.57", gateway: "192.168.1.1", subnet: "255.255.255.0", dns: "192.168.1.1", mac: "AA:BB:CC:00:4A:80",
        hostname: "scalebridge32", ap: false, staticFallback: false, timeValid: true, time: now(), lastSync: now() - 1800,
        tz: "Europe/Berlin" } });
    }
    if (p === "/api/update") {
      return json(res, 200, { current: "0.2.1", source: "https://github.com/rxhan/ScaleBridge32/releases/latest/download/ota.json",
        lastCheck: now() - 3600, nextCheckIn: 82800, failedVersion: "", published: "2027-01-10T12:00:00Z",
        notesUrl: "https://github.com/rxhan/ScaleBridge32/releases/tag/v0.2.1", size: 1712345, ...upd });
    }
    if (p === "/api/update/check") { await body(req); upd.state = "available"; upd.latest = "0.3.0"; upd.installable = true; return json(res, 200, { ok: true }); }
    if (p === "/api/update/install") {
      await body(req);
      upd.state = "downloading"; upd.done = 0; upd.installable = false;
      const iv = setInterval(() => { upd.done += 400000; if (upd.done >= 1712345) { upd.done = 1712345; upd.state = "installed"; clearInterval(iv); } }, 1000);
      return json(res, 200, { ok: true });
    }
    if (p === "/api/events") {
      res.writeHead(200, { "Content-Type": "text/event-stream", "Cache-Control": "no-cache" });
      for (const l of log) res.write(`event: log\ndata: ${l}\n\n`);
      const iv = setInterval(() => res.write(`event: log\ndata: ${new Date().toTimeString().slice(0, 8)} I sys: heap [heartbeat]: free=118432 min=84120 largest=61428\n\n`), 5000);
      req.on("close", () => clearInterval(iv));
      return undefined;
    }
    await body(req);
    return json(res, 200, { ok: true });
  }
  if (firmwarePage && p !== "/favicon.svg") {
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Content-Security-Policy": firmwarePage.csp });
    return res.end(firmwarePage.html);
  }
  const file = path.join(webDir, p === "/" ? "index.html" : path.normalize(p).replace(/^(\.\.[/\\])+/, ""));
  if (!file.startsWith(webDir) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
    res.writeHead(200, { "Content-Type": "text/html" });
    return fs.createReadStream(path.join(webDir, "index.html")).pipe(res);
  }
  const types = { ".html": "text/html", ".js": "application/javascript", ".css": "text/css", ".svg": "image/svg+xml" };
  res.writeHead(200, { "Content-Type": types[path.extname(file)] || "application/octet-stream" });
  return fs.createReadStream(file).pipe(res);
});

server.listen(port, () => console.log(`UI mock on http://localhost:${port}/ (password: "password")`));
