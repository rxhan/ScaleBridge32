# Testing

## Automated

```bash
pio test -e native     # protocol parser, session merger, Runalyze payload (needs a host gcc)
pio run                # builds esp32, esp32c3, esp32s3
```

## Hardware test plan

Flash a board over USB (first time) and open the serial monitor:

```bash
pio run -e esp32c3 -t upload        # or esp32 / esp32s3
pio device monitor -e esp32c3
```

For development, `include/secrets.h` (copy of `include/secrets.example.h`) can preset Wi-Fi, scale MAC,
admin password and one Runalyze token. Values from NVS (web UI) always win.

### 1. Boot and setup (phase 1 / 5)

- [ ] Log shows `ScaleBridge32 <version>`, chip, flash size, `heap [boot]`.
- [ ] Without Wi-Fi configuration the AP `ScaleBridge32-XXXX` appears; joining it opens the setup page
      (captive portal) on Android, iOS and a laptop.
- [ ] Setup: admin password + Wi-Fi from the scan list → device joins the home network,
      `http://scalebridge32.local/` works, the AP disappears about 2 minutes later.
- [ ] Wrong login password → error, increasing lock time.

### 2. Scale (phase 3)

Medisana app (VitaDock) disabled or out of range.

- [ ] Log level *debug* (System page) shows the raw frames.
- [ ] Step on the scale. Within a few seconds after the display shows the result:
      `scale ... seen`, `time sync sent`, `session ended (...)`, `N new measurement(s)`,
      `measurement P1 <date> ... kg`.
- [ ] Date/time of the measurement are correct (epoch). If they are off by ~40 years, set the epoch
      manually and report the detected value (`detected scale epoch: ...`).
- [ ] Weigh again within 60 s: no duplicate; the next session after the cooldown brings it.
- [ ] Two persons on the scale: both appear with the right person number.
- [ ] Stand on the scale with socks/shoes (no impedance): weight only, no fat/water values.
- [ ] Unpaired: clear the MAC on the Scale page → the first BS44x seen is adopted.

### 3. Runalyze (phase 4)

- [ ] Runalyze page: store token for the person, *Test token* → "valid".
- [ ] Wrong token → "invalid or expired", uploads for that person stop, other persons continue.
- [ ] *Send test measurement* (confirm) → entry visible in Runalyze; delete it there afterwards.
- [ ] Real weighing → entry in Runalyze with weight, fat, water, muscle, bone %.
- [ ] Offline buffer: unplug the router, weigh twice, reboot the board, plug the router back →
      both measurements are uploaded after reconnecting (queue survives reboot).

### 4. OTA and rollback (phase 6)

- [ ] System page: upload `.pio/build/<env>/firmware.bin` → progress bar, reboot, new build id shown,
      log `firmware confirmed after 60 s`.
- [ ] Upload the image of another chip → rejected ("image is for another chip").
- [ ] Upload a merged factory image → rejected ("not an application image").
- [ ] Rollback: build a test image that crashes 20 s after boot and upload it via the web UI:
      ```bash
      PLATFORMIO_BUILD_FLAGS=-DSB32_TEST_ROLLBACK pio run -e esp32c3
      ```
      Expected: crash → reboot → bootloader starts the previous image; System page shows
      "last update failed ... rolled back".

- [x] Crash report: `PLATFORMIO_BUILD_FLAGS=-DSB32_TEST_CRASH pio run -e esp32c3` crashes once after 90 s → the
      System page shows time, version and task; the downloaded file can be decoded (below).

Decode a crash report with the `firmware.elf` of exactly that build (releases: `…-<chip>.elf.gz`, unpack first):

```bash
~/.platformio/penv/bin/esp-coredump --chip esp32c3 info_corefile --core-format raw --core crash.bin \
  --gdb ~/.platformio/packages/tool-riscv32-esp-elf-gdb/bin/riscv32-esp-elf-gdb firmware.elf
```

A dump contains task stacks and may hold remains of secrets: never attach it to a public issue.

### 5. Update from GitHub

- [x] Update card: "not checked yet", check → result, manifest URL shown (mock and device).
- [x] No update (web or GitHub) while the running firmware is unconfirmed (device).
- [x] Unreachable server → error state, retry after 1 h (device).
- [x] Local test server (needs inbound connections from the Wi-Fi to the dev machine):
      ```bash
      SB32_VERSION_OVERRIDE=0.1.1 pio run -e esp32c3     # target image
      python3 scripts/make_ota_manifest.py --version 0.1.1 --dist <dir> --base-url http://<pc>:8099 --out <dir>/ota.json
      PLATFORMIO_BUILD_FLAGS="-DSB32_UPDATE_ALLOW_HTTP '-DSB32_UPDATE_MANIFEST_URL=\"http://<pc>:8099/ota.json\"'" pio run -e esp32c3
      ```
      Wrong `sha256` in the manifest → "SHA-256 mismatch", running firmware unchanged; correct manifest
      → install, reboot, version 0.1.1, log `update to 0.1.1 started`.
- [x] HTTPS end to end against a temporary GitHub pre-release (tag without `v`, so the release
      workflow does not run; build its images from a copy without `include/secrets.h`):
      redirect, CA bundle, 1.8 MB in 20 s, min heap 37 KB during the download.
- [x] Rolled-back update: release image built with `-DSB32_TEST_ROLLBACK` → installed, crashes,
      previous version boots, update card shows the version as failed, no automatic retry.

## Long-term test (phase 7)

Run each board for at least 7 days in normal use and collect the serial or web log.

- Heap: the `heap [heartbeat]` line (every 10 min) – `min` must stabilise, `largest` must not
  shrink steadily (fragmentation). Note the values in [`heap.md`](heap.md).
- Router reboot / Wi-Fi outage of > 3 min: the setup AP starts as fallback and stops again
  ~2 min after the reconnect; uploads resume.
- NTP: time stays correct across daylight-saving changes (time zone setting).
- Token expiry: let a token expire (or revoke it) → UI shows it as invalid, measurements stay queued.
- Power loss during an upload: queue intact after restart, no duplicate entries in Runalyze
  (a duplicate can occur if the power fails after Runalyze accepted the request but before the
  response arrived; see `runalyze-api.md`).
- Watch the reset reason in the boot log (`reset=`); anything but `power-on`/`software` is a bug.
