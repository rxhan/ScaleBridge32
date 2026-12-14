"use strict";
// Decodes BLE advertising data (AD structures, Core Spec Supplement part A) for the device
// details of the scale search. Lookup tables: btdata.js (self.BTDATA, curated selection).

(function (root) {
  const hexToBytes = (hex) => {
    const out = new Uint8Array((hex || "").length >> 1);
    for (let i = 0; i < out.length; i++) out[i] = parseInt(hex.substr(2 * i, 2), 16);
    return out;
  };
  const bytesToHex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
  const u16 = (b, i) => b[i] | (b[i + 1] << 8);
  const uuid16 = (v) => v.toString(16).padStart(4, "0");
  // 128-bit UUIDs are little endian on air
  const uuid128 = (b) => {
    const h = bytesToHex(Array.from(b).reverse());
    return `${h.slice(0, 8)}-${h.slice(8, 12)}-${h.slice(12, 16)}-${h.slice(16, 20)}-${h.slice(20)}`;
  };

  // Splits AD structures: [len][type][data…]; stops at a zero length or a truncated entry.
  function parseAd(bytes) {
    const out = [];
    let i = 0;
    while (i < bytes.length) {
      const len = bytes[i];
      if (!len || i + 1 + len > bytes.length) break;
      out.push({ type: bytes[i + 1], data: bytes.subarray(i + 2, i + 1 + len) });
      i += 1 + len;
    }
    return out;
  }

  // Address kind from the HCI address type and the two most significant bits (Core Vol 6, B 1.3).
  function addressKind(addr, addrType) {
    if (addrType === 0) return "public";
    const msb = parseInt((addr || "00").slice(0, 2), 16) >> 6;
    return msb === 3 ? "randomStatic" : msb === 1 ? "randomResolvable" : msb === 0 ? "randomNonResolvable" : "random";
  }

  const ouiOf = (addr) => (addr || "").replace(/:/g, "").slice(0, 6).toLowerCase();

  function describe(dev, data) {
    const D = data || root.BTDATA || {};
    const info = {
      addrKind: addressKind(dev.addr, dev.addrType),
      services: [], serviceData: [], manufacturer: [], names: [],
      flags: null, txPower: null, appearance: null, ouiVendor: null,
    };
    if (info.addrKind === "public" && D.oui) {
      const idx = D.oui[ouiOf(dev.addr)];
      if (idx !== undefined) info.ouiVendor = D.vendors[idx];
    }
    const svcName = (u) => (D.service && D.service[u]) || (u === "78b2" ? "Medisana BS44x" : null);
    const addService = (uuid, name) => { if (!info.services.some((s) => s.uuid === uuid)) info.services.push({ uuid, name }); };
    for (const ad of [...parseAd(hexToBytes(dev.adv)), ...parseAd(hexToBytes(dev.sr))]) {
      const d = ad.data;
      switch (ad.type) {
        case 0x01: info.flags = d[0]; break;
        case 0x02: case 0x03:
          for (let i = 0; i + 1 < d.length; i += 2) { const u = uuid16(u16(d, i)); addService(u, svcName(u)); }
          break;
        case 0x04: case 0x05:
          for (let i = 0; i + 3 < d.length; i += 4) addService(bytesToHex(Array.from(d.subarray(i, i + 4)).reverse()), null);
          break;
        case 0x06: case 0x07:
          for (let i = 0; i + 15 < d.length; i += 16) addService(uuid128(d.subarray(i, i + 16)), null);
          break;
        case 0x08: case 0x09: {
          const n = new TextDecoder().decode(d);
          if (!info.names.includes(n)) info.names.push(n);
          break;
        }
        case 0x0a: info.txPower = (d[0] << 24) >> 24; break;
        case 0x16:
          if (d.length >= 2) { const u = uuid16(u16(d, 0)); info.serviceData.push({ uuid: u, name: svcName(u), hex: bytesToHex(d.subarray(2)) }); }
          break;
        case 0x19:
          if (d.length >= 2) {
            const v = u16(d, 0);
            info.appearance = { value: v, category: (D.appearance && D.appearance[(v >> 6).toString(16)]) || null };
          }
          break;
        case 0xff:
          if (d.length >= 2) {
            const id = u16(d, 0);
            info.manufacturer.push({ id: uuid16(id), name: (D.company && D.company[uuid16(id)]) || null, hex: bytesToHex(d.subarray(2)) });
          }
          break;
        default: break;
      }
    }
    // the best single guess for the summary line
    info.vendor = (info.manufacturer.find((m) => m.name) || {}).name || info.ouiVendor ||
      (info.services.find((s) => s.name && D.company && Object.values(D.company).includes(s.name)) || {}).name || null;
    return info;
  }

  // Online lookup sends only the manufacturer part (OUI) of a public address.
  const lookupUrl = (addr) => `https://maclookup.app/macaddress/${ouiOf(addr).toUpperCase()}`;

  const api = { parseAd, hexToBytes, addressKind, describe, lookupUrl, ouiOf };
  root.BTINFO = api;
  if (typeof module !== "undefined") module.exports = api;
})(typeof self !== "undefined" ? self : globalThis);
