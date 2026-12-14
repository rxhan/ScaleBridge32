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
