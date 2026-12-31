# ScaleBridge32

**Medisana BS444 (and BW 360 connect) → Runalyze bridge on an ESP32.**
ScaleBridge32 receives the measurements of a Medisana BS444 (and the compatible BS410 / BS430 / BS440)
Bluetooth body-composition scale and uploads them to [Runalyze](https://runalyze.com) via the
Personal API. No smartphone, no vendor cloud, no extra server.

<p>
  <img src="docs/images/status-desktop.png" alt="Status page" width="62%">
  <img src="docs/images/status-mobile.png" alt="Status page on a phone (dark mode)" width="30%">
</p>

> ScaleBridge32 is an independent hobby project. It is **not affiliated with, endorsed or supported by
> Medisana AG or RUNALYZE**. All product names are trademarks of their respective owners.

## Features

- Picks up every weighing automatically: weight, body fat, water, muscle and bone mass,
  including the history stored in the scale (up to 30 measurements per user).
- **Blood pressure (optional):** receives the readings of a Medisana BW 360 connect wrist monitor, assigns
  its two users to persons and corrects its clock.
- Scale search with device details: address type, vendor (company ID / OUI), services, raw advertising
  data – handy for pairing and for reporting new scale models.
- Up to 8 scale users, each with its own Runalyze token (or ignored).
- Uploads over HTTPS with real certificate verification; offline buffer for 100 measurements with
  retry and backoff, survives reboots.
- Token health check, test upload, clear error when a token is invalid or expired.
- Web UI (German, mobile friendly, dark mode): first-time setup with captive portal, status, Wi-Fi,
  scale pairing, Runalyze users, system settings, live log.
- Admin password, config export/import (secrets only on request), factory reset.
- Firmware update from the browser with image validation and **automatic rollback** if the new
  firmware does not start properly.
- **Updates from GitHub releases:** daily check, install with one click, optional automatic install
  at night. Images are verified (chip, size, SHA-256 from the release manifest) over HTTPS with
  certificate validation; a version that fails to start is rolled back and never retried automatically.
- System page with hardware, software, memory, storage and network details.
- **Power saving (optional):** weekly sleep schedule in 15-minute slots (deep sleep), Wi-Fi only when
  needed, wake-up by a contact (e.g. built into the scale), status LED.
- **MQTT (optional)** with TLS, authentication and Home Assistant discovery; **REST API** with an API key.
  See [docs/integration.md](docs/integration.md).
- One code base for ESP32, ESP32-C3 and ESP32-S3.

## Supported hardware

| Scale | Status |
|---|---|
| Medisana BS444 | target device (2010 epoch) |
| Medisana BS440, BS410, BS430 | same protocol per [keptenkurk/BS440](https://github.com/keptenkurk/BS440) and [openScale](https://github.com/oliexdev/openScale); untested |
| Medisana BW 360 connect (blood pressure, AOJ-35C) | tested with a real device (pairing, transfer, upload; [protocol](docs/protocol-bw360.md)) |

| Board | PlatformIO env | Notes |
|---|---|---|
| ESP32 (classic) DevKitC / WROOM-32, 4 MB flash | `esp32` | USB-UART (CP210x/CH340) |
| ESP32-C3 DevKitM-1 / SuperMini, 4 MB flash | `esp32c3` | native USB, smallest RAM – tested budget in [heap.md](docs/heap.md) |
| ESP32-S3 DevKitC-1, ≥ 4 MB flash | `esp32s3` | either USB port |

Any board with one of these chips and at least 4 MB flash should work.

## Quickstart

### 1. Flash

**From the browser (no toolchain):** open the web installer at
<https://rxhan.github.io/ScaleBridge32/> in Chrome or Edge, connect the board via USB and click *Install*.

**With the release files:** download `scalebridge32-<version>-<chip>-factory.bin` from the
[releases](https://github.com/rxhan/ScaleBridge32/releases) and flash it to offset `0x0`:

```bash
esptool --chip esp32c3 write-flash 0x0 scalebridge32-0.1.0-esp32c3-factory.bin
```

**From source:** see [docs/development-setup.md](docs/development-setup.md), then

```bash
pio run -e esp32c3 -t upload && pio device monitor -e esp32c3
```

### 2. Set up

1. Join the Wi-Fi `ScaleBridge32-XXXX` with your phone; the setup page opens (otherwise go to
   `http://192.168.4.1/`).
2. Choose an admin password and your home Wi-Fi.
3. Open `http://scalebridge32.local/` (or the IP from your router) and log in.
4. **Scale:** weigh yourself completely (see below), then *Start search* and *Use* the entry marked *Medisana BS44x*
   (or simply weigh yourself – the first BS44x seen is paired automatically).
5. **Runalyze:** in Runalyze go to *Settings → Personal API* and create a token with the permission
   **Health Weight: Read + Write** (write for uploads, read for *Test token*; nothing else is needed).
   For the blood pressure monitor add **Health Blood Pressure: Write**.
   Paste it for your user number (1–8) on the scale, enable the user, *Test token*.
6. Weigh yourself. The measurement appears on the status page and in Runalyze a few seconds later.

> **The scale only transmits after a complete measurement:** barefoot, assigned to one of the
> scale's user profiles, with body fat etc. shown. A weight-only reading (e.g. with socks) is not sent
> and the scale is not visible in the search. On the display, a **blinking Bluetooth symbol** means
> the scale is looking for a connection; a **steady symbol** means it is connected and transmitting.

Turn off Bluetooth sync in the Medisana *VitaDock* app (or keep the phone away): the scale only
talks to one device at a time.

## Screenshots

| | |
|---|---|
| ![Runalyze users](docs/images/runalyze.png) | ![Devices: scale and blood pressure monitor](docs/images/scale.png) |
| ![System](docs/images/system.png) | ![Live log](docs/images/log.png) |
| ![Setup on a phone](docs/images/setup-mobile.png) | ![Test upload confirmation](docs/images/runalyze-test-dialog.png) |

## Troubleshooting

| Symptom | What to do |
|---|---|
| Scale not found / sends nothing | Weigh completely: barefoot, with a user profile on the scale, until body fat is shown. Only then does the Bluetooth symbol on the display blink and the scale advertise. If it never blinks, the reading was not assigned to a profile. |
| No measurement arrives | Log page → set log level *debug*, weigh again. If `scale ... seen` never appears, check the MAC on the *Geräte* page, disable the VitaDock app, move the board closer (< 5 m). |
| Measurement date is decades off | Set *Timestamp epoch* on the *Geräte* page manually (BS444/BS410: 2010, BS430/BS440: Unix) and report your model. |
| `Token without write permission` | Create a token with *Health Weight: Write*. |
| Blood pressure stays in the buffer | The token lacks *Health Blood Pressure: Write*. Add it, then press *Token testen*. |
| Blood pressure reading never arrives | Monitor and ESP32 must be active at the same time; measure while the ESP32 is awake (sleep schedule on the *Energie* page). |
| `Token invalid or expired` | Runalyze tokens expire. Create a new one and store it; queued measurements are sent afterwards. |
| Upload fails with `network` | Check internet access and time sync (status page). Measurements stay in the buffer. |
| Device not reachable as `scalebridge32.local` | Some networks/Android versions do not resolve mDNS – use the IP shown in your router. |
| Lost Wi-Fi / moved | After 3 minutes without connection the setup Wi-Fi `ScaleBridge32-XXXX` appears again. |
| Forgot the admin password | Flash the factory image again (erases all settings) or use `esptool erase-flash` first. |
| Update did not start | The previous firmware is restored automatically; the *System* page shows a hint. |

More details: [Benutzeranleitung (Deutsch)](docs/de/anleitung.md) ·
[Architecture](docs/architecture.md) · [BLE protocol: scale](docs/protocol-bs44x.md), [blood pressure](docs/protocol-bw360.md) ·
[Runalyze API](docs/runalyze-api.md) · [Testing](docs/testing.md) · [Changelog](CHANGELOG.md)

## Privacy and security

- Data flows only from the scale and the blood pressure monitor to the ESP32 and from there to `runalyze.com`.
- Tokens and passwords are stored in the ESP32's NVS, are never shown again in the UI and never logged.
- The web UI uses plain HTTP inside your network. Do not expose the device to the internet.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Reports for other Medisana models are very welcome –
please use the *New scale* issue template and attach a debug log.

## Credits

The protocol description is based on the work of
[keptenkurk/BS440](https://github.com/keptenkurk/BS440) (MIT) and
[oliexdev/openScale](https://github.com/oliexdev/openScale) (GPL-3.0). ScaleBridge32 contains an
independent implementation; no code was copied.
Blood pressure monitor: captures from [bkbilly/medisanabp_ble](https://github.com/bkbilly/medisanabp_ble/pull/12),
model identifiers from [michelnet/homeassistant-medisana-ble](https://github.com/michelnet/homeassistant-medisana-ble).
Vendor and service names in the device details are a small selection from the
[Bluetooth SIG Assigned Numbers](https://www.bluetooth.com/specifications/assigned-numbers/) and the
[IEEE MA-L registry](https://standards-oui.ieee.org/), generated by `scripts/gen_bt_tables.py`.

## License

[MIT](LICENSE)
