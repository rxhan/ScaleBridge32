#!/usr/bin/env python3
"""Generate web/btdata.js: a small, curated lookup table for the BLE device details in the web UI.

Inputs (downloaded by hand, not part of the repository):
  --sig DIR   Bluetooth SIG "assigned_numbers" files:
              company_identifiers.yaml, service_uuids.yaml, member_uuids.yaml, appearance_values.yaml
              (https://bitbucket.org/bluetooth-SIG/public/src/main/assigned_numbers/)
  --oui FILE  IEEE MA-L registry, https://standards-oui.ieee.org/oui/oui.csv

Only a curated selection is exported (vendors and services that are likely to show up next to a
bathroom scale); the full registries are not redistributed.
"""
import argparse
import csv
import json
import pathlib
import re

# (display name, regex on the SIG company name) – consumer devices, health/fitness, BLE chip vendors
COMPANIES = [
    ("Apple", r"^Apple, Inc\.$"), ("Microsoft", r"^Microsoft$"), ("Google", r"^Google LLC$"),
    ("Samsung", r"^Samsung Electronics Co\. Ltd\.$"), ("Xiaomi", r"^Xiaomi Inc\.$"),
    ("Huawei", r"^HUAWEI Technologies Co\., Ltd\.?$"), ("Huami (Amazfit/Zepp)", r"^Anhui Huami"),
    ("Sony", r"^Sony Corporation$"), ("LG Electronics", r"^LG Electronics"), ("Amazon", r"^Amazon\.com Services"),
    ("Meta", r"^Meta Platforms, Inc\.$"), ("Bose", r"^Bose Corporation$"), ("Harman (JBL)", r"^Harman International"),
    ("Sonos", r"^Sonos Inc$"), ("Bang & Olufsen", r"^Bang & Olufsen"), ("Logitech", r"^Logitech International"),
    ("Garmin", r"^Garmin International, Inc\.$"), ("Polar", r"^Polar Electro (OY|Europe B\.V\.)$"),
    ("Suunto", r"^Suunto Oy$"), ("Wahoo", r"^Wahoo Fitness"), ("Oura", r"^Oura Health"),
    ("Withings", r"^Withings$"), ("Beurer", r"^Beurer GmbH$"),
    ("Omron", r"^(OMRON Corporation|Omron Healthcare Co\., LTD)$"), ("Tile", r"^Tile, Inc\.$"),
    ("Signify (Philips Hue)", r"^Signify Netherlands"),
    ("Ruuvi", r"^Ruuvi Innovations"), ("Tuya", r"^Hangzhou Tuya"), ("Eufy/Anker", r"^Anker Innovations"),
    ("Tesla", r"^Tesla"), ("Nintendo", r"^Nintendo Co\., Ltd\.$"), ("OnePlus", r"^OnePlus"),
    ("Motorola", r"^Motorola$"), ("Nothing", r"^NOTHING TECHNOLOGY LIMITED$"),
    ("Espressif", r"^Espressif"), ("Nordic Semiconductor", r"^Nordic Semiconductor ASA$"),
    ("Texas Instruments", r"^Texas Instruments Inc\.$"), ("Qualcomm", r"^Qualcomm$"),
    ("Broadcom", r"^Broadcom Corporation$"), ("Realtek", r"^Realtek Semiconductor"),
    ("Silicon Labs", r"^Silicon Laboratories$"), ("Telink", r"^Telink Semiconductor"),
    ("Infineon/Cypress", r"^Cypress Semiconductor$"),
    ("Microchip", r"^Microchip Technology Inc\.$"), ("Murata", r"^Murata Manufacturing"),
]

# IEEE organisations whose public addresses are worth naming (chip/module vendors + big brands)
OUI_VENDORS = [  # phones/brands with thousands of OUIs are left out: they advertise with random addresses
    ("Espressif", r"^Espressif"), ("Texas Instruments", r"^Texas Instruments$"),
    ("Silicon Labs", r"^Silicon Laboratories$"), ("Microchip", r"^Microchip Technology"),
    ("Murata", r"^Murata Manufacturing"), ("u-blox", r"^u-blox"), ("Telink", r"^Telink"),
    ("Realtek", r"^REALTEK SEMICONDUCTOR"), ("Nordic Semiconductor", r"^Nordic Semiconductor"),
    ("Infineon/Cypress", r"^(CYPRESS SEMICONDUCTOR|Infineon AG)$"), ("Quectel", r"^Quectel"),
    ("AzureWave", r"^AzureWave"), ("Raspberry Pi", r"^Raspberry Pi"),
    ("Garmin", r"^Garmin International$"), ("Polar", r"^Polar Electro"), ("Withings", r"^Withings"),
    ("Logitech", r"^Logitech"),
]

SERVICES = {  # 16-bit UUIDs of the Bluetooth SIG (standard GATT services and selected member UUIDs)
    "standard": r"^(Generic Access|Generic Attribute|Device Information|Battery|Heart Rate|Blood Pressure|"
                r"Health Thermometer|Glucose|Weight Scale|Body Composition|User Data|Current Time|"
                r"Environmental Sensing|Running Speed and Cadence|Cycling Speed and Cadence|Cycling Power|"
                r"Fitness Machine|Human Interface Device|Pulse Oximeter|Continuous Glucose Monitoring|"
                r"Location and Navigation|Immediate Alert|Link Loss|Tx Power|Mesh Provisioning|Mesh Proxy)$",
}

# Member (vendor-specific) 16-bit service UUIDs, matched leniently on the owner name
MEMBER_OWNERS = [
    ("Google", r"^Google"), ("Apple", r"^Apple"), ("Microsoft", r"^Microsoft"), ("Samsung", r"^Samsung Electronics"),
    ("Xiaomi", r"^(Xiaomi|Beijing Xiaomi)"), ("Huawei", r"^Huawei"), ("Sony", r"^Sony"), ("Amazon", r"^Amazon"),
    ("Meta", r"^(Meta Platforms|Facebook)"), ("Tile", r"^Tile"), ("Garmin", r"^Garmin"), ("Fitbit", r"^Fitbit"),
    ("Polar", r"^Polar Electro"), ("Suunto", r"^Suunto"), ("Withings", r"^Withings"), ("Logitech", r"^Logitech"),
    ("Bose", r"^Bose"), ("Sonos", r"^Sonos"), ("Philips/Signify", r"^(Signify|Philips Lighting)"),
    ("Tuya", r"^Hangzhou Tuya"), ("Nordic Semiconductor", r"^Nordic Semiconductor"), ("Espressif", r"^Espressif"),
]


def yaml_entries(path, key):
    """Very small parser for the flat SIG yaml lists: '- <key>: 0x..' followed by 'name: ...'."""
    out, val = [], None
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        m = re.match(rf"\s*- {key}:\s*0x([0-9A-Fa-f]+)", line)
        if m:
            val = int(m.group(1), 16)
            continue
        m = re.match(r"""\s*name:\s*['"]?(.*?)['"]?\s*$""", line)
        if m and val is not None:
            out.append((val, m.group(1).replace("''", "'")))
            val = None
    return out


def appearance_categories(path):
    out, cat = {}, None
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        m = re.match(r"\s*- category:\s*0x([0-9A-Fa-f]+)", line)
        if m:
            cat = int(m.group(1), 16)
            continue
        m = re.match(r"\s{1,3}name:\s*'?(.*?)'?\s*$", line)
        if m and cat is not None:
            out[cat] = m.group(1)
            cat = None
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sig", required=True)
    ap.add_argument("--oui", required=True)
    ap.add_argument("--out", default=str(pathlib.Path(__file__).resolve().parent.parent / "web" / "btdata.js"))
    a = ap.parse_args()
    sig = pathlib.Path(a.sig)

    companies = yaml_entries(sig / "company_identifiers.yaml", "value")
    comp = {}
    for label, rx in COMPANIES:
        hits = [v for v, n in companies if re.search(rx, n)]
        if not hits:
            print(f"warning: no company id for {label}")
        for v in hits:
            comp[f"{v:04x}"] = label

    services = {}
    for v, n in yaml_entries(sig / "service_uuids.yaml", "uuid"):
        if re.search(SERVICES["standard"], n):
            services[f"{v:04x}"] = n
    for v, n in yaml_entries(sig / "member_uuids.yaml", "uuid"):
        for label, rx in MEMBER_OWNERS:
            if re.search(rx, n, re.I):
                services[f"{v:04x}"] = label
                break

    cats = appearance_categories(sig / "appearance_values.yaml")

    vendors, ouis = [], {}
    with open(a.oui, newline="", encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f) if r["Registry"] == "MA-L"]
    for label, rx in OUI_VENDORS:
        hits = [r["Assignment"].lower() for r in rows if re.search(rx, r["Organization Name"].strip(), re.I)]
        if not hits:
            print(f"warning: no OUI for {label}")
            continue
        vendors.append(label)
        for h in hits:
            ouis[h] = len(vendors) - 1

    data = {"company": comp, "service": services, "appearance": {f"{k:x}": v for k, v in sorted(cats.items())},
            "vendors": vendors, "oui": ouis}
    js = ("// Generated by scripts/gen_bt_tables.py – do not edit.\n"
          "// Curated selection from the Bluetooth SIG Assigned Numbers and the IEEE MA-L registry.\n"
          "self.BTDATA = " + json.dumps(data, separators=(",", ":"), ensure_ascii=False) + ";\n")
    pathlib.Path(a.out).write_text(js, encoding="utf-8")
    print(f"{a.out}: {len(comp)} company ids, {len(services)} services, {len(cats)} appearance categories, "
          f"{len(ouis)} OUIs of {len(vendors)} vendors, {len(js)} bytes")


if __name__ == "__main__":
    main()
