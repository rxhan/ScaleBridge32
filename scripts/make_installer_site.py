#!/usr/bin/env python3
"""Assemble the ESP Web Tools installer site for GitHub Pages.

Copies site/ and the factory images from --dist into --out and writes
manifest.json (one build per chip family; ESP Web Tools picks the right one).
"""
import argparse
import json
import pathlib
import shutil

CHIPS = {"esp32": "ESP32", "esp32c3": "ESP32-C3", "esp32s3": "ESP32-S3"}

ap = argparse.ArgumentParser()
ap.add_argument("--version", required=True)
ap.add_argument("--dist", required=True)
ap.add_argument("--out", required=True)
a = ap.parse_args()

root = pathlib.Path(__file__).resolve().parent.parent
out = pathlib.Path(a.out)
shutil.rmtree(out, ignore_errors=True)
shutil.copytree(root / "site", out)
(out / "firmware").mkdir()

builds = []
for env, family in CHIPS.items():
    src = pathlib.Path(a.dist) / f"scalebridge32-{a.version}-{env}-factory.bin"
    if not src.exists():
        raise SystemExit(f"missing {src}")
    dst = out / "firmware" / src.name
    shutil.copy(src, dst)
    builds.append({"chipFamily": family, "parts": [{"path": f"firmware/{src.name}", "offset": 0}]})

manifest = {
    "name": "ScaleBridge32",
    "version": a.version,
    "new_install_prompt_erase": True,
    "builds": builds,
}
(out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
html = (out / "index.html").read_text(encoding="utf-8").replace("{{VERSION}}", a.version)
(out / "index.html").write_text(html, encoding="utf-8")
print(f"installer site for {a.version} written to {out}")
