// Unit tests for web/btinfo.js (BLE advertising decoder). Run: node scripts/test_btinfo.js
"use strict";
const assert = require("assert");
const path = require("path");
global.self = global;
require(path.join(__dirname, "..", "web", "btdata.js"));
const B = require(path.join(__dirname, "..", "web", "btinfo.js"));

let n = 0;
const test = (name, fn) => { fn(); n++; console.log(`ok - ${name}`); };

test("AD structures, truncated tail ignored", () => {
  const ads = B.parseAd(B.hexToBytes("020106" + "03ff4c00" + "05ff"));
  assert.deepStrictEqual(ads.map((a) => a.type), [0x01, 0xff]);
});

test("address kinds", () => {
  assert.strictEqual(B.addressKind("ec:da:3b:00:00:01", 0), "public");
  assert.strictEqual(B.addressKind("c4:00:00:00:00:01", 1), "randomStatic");
  assert.strictEqual(B.addressKind("4a:00:00:00:00:01", 1), "randomResolvable");
  assert.strictEqual(B.addressKind("2a:00:00:00:00:01", 1), "randomNonResolvable");
});

test("scale-like advertisement", () => {
  // flags, 16-bit UUID 0x78B2, appearance 0x0C80 (weight scale), tx power -4, name "0202B6"
  const adv = "020106" + "0303b278" + "0319800c" + "020afc" + "07093032303242 36".replace(/ /g, "");
  const i = B.describe({ addr: "ec:da:3b:12:34:56", addrType: 0, adv, sr: "" });
  assert.strictEqual(i.addrKind, "public");
  assert.strictEqual(i.ouiVendor, "Espressif");
  assert.deepStrictEqual(i.services, [{ uuid: "78b2", name: "Medisana BS44x" }]);
  assert.strictEqual(i.appearance.category, "Weight Scale");
  assert.strictEqual(i.txPower, -4);
  assert.deepStrictEqual(i.names, ["0202B6"]);
  assert.strictEqual(i.flags, 6);
});

test("manufacturer data and standard service names", () => {
  const adv = "1aff4c000215" + "00".repeat(21) + "03030f18";
  const i = B.describe({ addr: "5c:e9:1e:aa:bb:cc", addrType: 1, adv, sr: "" });
  assert.strictEqual(i.addrKind, "randomResolvable");
  assert.strictEqual(i.manufacturer[0].id, "004c");
  assert.strictEqual(i.manufacturer[0].name, "Apple");
  assert.strictEqual(i.vendor, "Apple");
  assert.deepStrictEqual(i.services, [{ uuid: "180f", name: "Battery" }]);
  assert.strictEqual(i.ouiVendor, null);  // no OUI lookup for random addresses
});

test("128-bit UUID and service data from the scan response", () => {
  const sr = "11079e" + "ca dc 24 0e e5 a9 e0 93 f3 a3 b5 01 00 40 6e".replace(/ /g, "") + "0516aafe0102";
  const i = B.describe({ addr: "aa:bb:cc:dd:ee:ff", addrType: 1, adv: "", sr });
  assert.strictEqual(i.services[0].uuid, "6e400001-b5a3-f393-e0a9-e50e24dcca9e");
  assert.deepStrictEqual(i.serviceData[0], { uuid: "feaa", name: "Google", hex: "0102" });
});

test("lookup URL carries only the OUI", () => {
  assert.strictEqual(B.lookupUrl("ec:da:3b:12:34:56"), "https://maclookup.app/macaddress/ECDA3B");
});

console.log(`${n} tests passed`);
