#!/usr/bin/env python3
"""Write ota.json for the firmware's GitHub update check.

  make_ota_manifest.py --version 0.2.0 --dist dist --base-url URL --notes URL --out dist/ota.json

--base-url is the download directory of the release
(https://github.com/OWNER/REPO/releases/download/vX.Y.Z); every app image
scalebridge32-<version>-<env>.bin in --dist becomes one build entry.
"""
import argparse
import datetime
import hashlib
import json
import pathlib
import re

ap = argparse.ArgumentParser()
ap.add_argument("--version", required=True)
ap.add_argument("--dist", required=True)
ap.add_argument("--base-url", required=True)
ap.add_argument("--notes", default="")
ap.add_argument("--out", required=True)
a = ap.parse_args()

builds = {}
pattern = re.compile(rf"^scalebridge32-{re.escape(a.version)}-([a-z0-9]+)\.bin$")
for f in sorted(pathlib.Path(a.dist).iterdir()):
    m = pattern.match(f.name)
    if not m:
        continue  # factory images, checksums, ...
    data = f.read_bytes()
    builds[m.group(1)] = {
        "url": f"{a.base_url.rstrip('/')}/{f.name}",
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }
if not builds:
    raise SystemExit("no app images found")

manifest = {
    "name": "ScaleBridge32",
    "version": a.version,
    "published": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "notes": a.notes,
    "builds": builds,
}
pathlib.Path(a.out).write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
print(f"{a.out}: {a.version}, builds: {', '.join(builds)}")
