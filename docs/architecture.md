# Architecture

ScaleBridge32 is a single Arduino-ESP32 firmware. Everything runs in the Arduino `loop()` task except
the NimBLE host task (BLE callbacks), the AsyncTCP task (web requests) and the Wi-Fi/lwIP tasks of
ESP-IDF. Callbacks never do slow work themselves: they copy data into queues or set flags that the
main loop picks up.

## Modules

```mermaid
flowchart LR
  subgraph loop["Arduino loop task"]
    BLE["ble/scale_client<br/>scan · connect · time sync"]
    SES["scale/session + bs44x<br/>parse · merge · dedupe"]
    UP["runalyze/uploader<br/>queue worker · token check"]
    CLI["runalyze/client<br/>HTTPS (x509 bundle)"]
    NET["net<br/>Wi-Fi STA/AP · DNS · mDNS · NTP"]
    OTA["system/ota<br/>rollback confirm"]
    PWR["system/power<br/>schedule · deep sleep · wake pin"]
    MQ["net/mqtt<br/>publish · HA discovery"]
    LED["system/led"]
  end
  subgraph async["AsyncTCP task"]
    WEB["web/server<br/>JSON API · SSE · static UI"]
  end
  NIM["NimBLE host task"] -- "indications → FreeRTOS queue" --> BLE
  BLE --> SES -- "measurements" --> UP
  UP <--> Q[("storage/upload_queue<br/>LittleFS ring buffer")]
  UP --> CLI -- "POST bodyComposition / bloodPressure" --> RZ(("runalyze.com"))
  WEB -- "flags / requests" --> UP
  WEB -- "flags" --> NET
  WEB -- "flags" --> BLE
  WEB -- "upload chunks" --> OTA
  CFG[("config<br/>NVS: settings · tokens · state")] --- BLE & UP & WEB & NET
  LOG["system/log<br/>ring buffer"] -- "SSE" --> WEB
```

| Directory | Content | Hardware-independent |
|---|---|---|
| `src/scale/` | BS44x frame parser, epoch detection, session merger; blood pressure profile (`bloodpressure`); `Measurement` (weighing or blood pressure) | yes (native tests) |
| `src/runalyze/payload.*` | JSON body for Runalyze | yes (native tests) |
| `src/runalyze/client.*`, `uploader.*` | HTTPS client, upload worker | no |
| `src/ble/` | NimBLE central | no |
| `src/net/` | Wi-Fi station, setup AP + captive DNS, mDNS, NTP | no |
| `src/storage/` | persistent upload queue (LittleFS) | no |
| `src/config/` | NVS-backed settings, write-only tokens, runtime state | no |
| `src/web/` | ESPAsyncWebServer API, SSE log, embedded UI | no |
| `src/system/` | logger, heap/sysinfo, version, OTA/rollback | no |
| `web/` | UI sources (HTML/CSS/JS), bundled into one page and gzip-embedded at build time | – |

## Weighing → Runalyze

```mermaid
sequenceDiagram
  autonumber
  participant S as BS44x scale
  participant B as ble/scale_client
  participant X as scale/session
  participant U as uploader
  participant Q as upload queue (LittleFS)
  participant R as runalyze.com
  S-->>B: advertising (after weighing)
  Note over B: passive scan, MAC matches
  B->>S: connect, discover service 0x78B2
  B->>S: subscribe 0x8A21 / 0x8A22 / 0x8A82 (indications)
  B->>S: write 0x8A81 = 02 + time (scale epoch)
  loop stored history
    S-->>B: weight frame (0x8A21)
    S-->>B: body frame (0x8A22)
  end
  Note over B: idle 5 s, scale disconnects or 90 s limit
  B->>S: disconnect
  B->>X: frames
  X-->>B: merged measurements (newer than last queued, plausible)
  B->>U: submit(measurements)
  U->>Q: push (person active + token)
  Note over U: Wi-Fi + NTP ok, no BLE session
  U->>B: pause (BLE stack shut down)
  U->>R: POST /api/v1/metrics/bodyComposition (token header)
  R-->>U: 2xx / 401 / 4xx / 5xx
  U->>Q: remove (2xx, rejected 4xx) or keep + backoff
  U->>B: resume (BLE stack restarted)
```

## Upload queue states

```mermaid
stateDiagram-v2
  [*] --> Queued: measurement of an active person with token
  Queued --> Uploaded: 2xx
  Queued --> Queued: 5xx / 429 / network → backoff 30 s … 1 h
  Queued --> Blocked: 401/403 → token marked invalid
  Blocked --> Queued: new token stored
  Queued --> Dropped: other 4xx (rejected)
  Queued --> Dropped: person deactivated / token removed
  Queued --> Dropped: queue full (100) → oldest overwritten
  Uploaded --> [*]
  Dropped --> [*]
```

## Network and setup

```mermaid
stateDiagram-v2
  [*] --> SetupAP: no Wi-Fi configured
  [*] --> Station: Wi-Fi configured
  SetupAP --> Station: credentials saved (AP lingers 2 min)
  Station --> FallbackAP: not connected for 3 min
  FallbackAP --> Station: connected (AP stops after 2 min)
  Station --> Station: reconnect with backoff 5 s … 5 min
```

The setup AP `ScaleBridge32-XXXX` is open; a DNS server answers every name with the AP address and
the usual OS connectivity probes are redirected (captive portal). Without an admin password only the
setup endpoints are reachable; afterwards every API call needs a session cookie.

## Firmware update and rollback

```mermaid
sequenceDiagram
  participant W as Browser
  participant O as system/ota
  participant BL as Bootloader
  W->>O: POST /api/ota (multipart .bin)
  Note over O: session + X-SB32 checked in the upload handler<br/>magic 0xE9, chip id, app descriptor, size
  O->>O: Update.write → inactive OTA slot
  O-->>W: 200, reboot
  O->>BL: restart
  BL->>O: boot new image (state PENDING_VERIFY)
  alt runs ≥ 60 s with network (or 5 min)
    O->>O: esp_ota_mark_app_valid_cancel_rollback()
  else crash / reset before that
    BL->>BL: mark invalid, boot previous image
    Note over O: UI shows "update rolled back"
  end
```

### Update from GitHub releases (`update/fwupdate`)

The release workflow attaches `ota.json` (generated by `scripts/make_ota_manifest.py`):

```json
{ "name": "ScaleBridge32", "version": "0.2.0", "published": "…", "notes": "https://github.com/…/releases/tag/v0.2.0",
  "builds": { "esp32c3": { "url": "https://github.com/…/releases/download/v0.2.0/scalebridge32-0.2.0-esp32c3.bin",
                           "size": 1712345, "sha256": "…" } } }
```

- The firmware fetches `releases/latest/download/ota.json` (pre-releases are not "latest") over HTTPS
  with the built-in CA bundle, following GitHub's redirect to its download host. 404 = no release yet.
- Check: 3 min after boot (15 s after a timer wake-up if overdue, the device stays awake for it), then every
  24 h + up to 1 h random jitter (retry after 1 h on errors). Always on while auto-update is enabled.
  Manual check and install from the System page. All network work runs in the loop task; the BLE
  stack is paused for it (TLS heap), and never during a scale session.
- Install: `ota::claim()` (excludes the web upload), image header checked on the first 4 KB block
  (same check as the web upload), written with `Update`, SHA-256 compared before `Update.end()`.
  Any mismatch aborts and leaves the running firmware untouched.
- No update while the running image is still `PENDING_VERIFY`: the other slot holds the last good
  firmware until the new one confirms itself.
- The version being installed is stored in NVS (`upend`) and cleared only once the new image has
  confirmed itself. If the device comes back with another version, the update was rolled back: the
  version is remembered (`ufail`) and not installed automatically again (a manual install is still
  possible; the block is dropped once that or a newer version runs).
- Auto-update (opt-in): only state `available`, local time 02:00–05:00, empty upload queue,
  image confirmed, not the failed version (rules in `update/autoplan`, unit tested).
- Auto-update with a sleep schedule: the version found by the last check is kept in RTC memory. If it is
  wanted, the sleep timer is shortened to 02:01; the device then looks the release up again, installs it and
  stays awake until the new image has confirmed itself. Limits per night: 15 min, 3 failed attempts; then
  the next night. A download is aborted after 10 min. Without a waiting release there is no extra wake-up.
- Development: `SB32_UPDATE_MANIFEST_URL` overrides the manifest URL; `SB32_UPDATE_ALLOW_HTTP` allows
  plain HTTP for a local test server; `SB32_VERSION_OVERRIDE=x.y.z pio run` builds a test version.

## Power saving (`system/power`, `net`)

- **Schedule:** 7 × 96 bits in NVS. In a sleep slot the device enters deep sleep as soon as nothing
  holds it for 5 s: setup mode, no valid clock, boot grace (5 min after a cold boot), web UI use
  (5 min), pin wake window, contact still closed, BLE session, OTA/update/unconfirmed image,
  maintenance wake (90 s), buffered uploads or MQTT messages (at most 3 min).
- **Wake-up:** timer at the start of the next awake slot or for a waiting auto-update (at least every `wakeEvery` h, default 6, for 90 s with Wi-Fi on), and the
  wake pin (ext0 on ESP32/ESP32-S3 with RTC pull resistor; GPIO wake-up on ESP32-C3, GPIO 0-5).
  The system time survives deep sleep (RTC); `net` keeps the "clock valid" flag and the time of the
  last NTP sync in RTC memory.
- **Wi-Fi-off mode:** `net::require(User, bool)` collects requests (uploader, MQTT, updater). Wi-Fi is
  on while a request is open, during the boot/web grace of `power`, or for an NTP refresh (older
  than 12 h). Otherwise `WiFi.mode(WIFI_OFF)`.
- **Status LED** (`system/led`): plain GPIO or one WS2812 (not on the classic ESP32: the RMT driver
  needs IRAM there). The level is held during deep sleep.

## MQTT and REST API

See [integration.md](integration.md). MQTT runs in the loop task; with TLS it uses the same pattern
as the Runalyze upload (BLE paused, short connection). REST requests under `/api/v1/` are
authenticated by the API key in the web server middleware instead of the session cookie.

## Security notes

- Admin password: salted SHA-256 in NVS; sessions are random 128-bit tokens in RAM (4 slots,
  7 days idle timeout) sent as `HttpOnly; SameSite=Strict` cookie.
- Every non-GET API call needs the header `X-SB32` (CSRF protection); login attempts are throttled
  exponentially (2 s … 64 s).
- Runalyze tokens are write-only: no API returns them (except an explicit export with secrets);
  they are never logged.
- TLS to Runalyze is verified against the ESP x509 certificate bundle.
- The UI is served as **one bundled page** (scripts, style sheet and icon inlined by
  `scripts/embed_web.py`). Separate files made the browser open ~6 parallel connections; on the
  ESP32-C3 that took free heap below 1 KB and left it so fragmented that TLS failed afterwards
  (MQTT "SSL - Memory allocation failed", 2026-12-15).
- Strict Content-Security-Policy: the inlined blocks are allowed by their SHA-256 hashes only, no
  `unsafe-inline`; styles are set through the CSSOM (`el.style`), never as `style` attributes.
- `MOCK_FIRMWARE=1 node scripts/ui_mock.js` serves exactly this bundle with its CSP for UI tests.
- Plain HTTP on the local network: the admin password crosses the LAN unencrypted at login,
  as with most embedded devices. Do not expose the device to the internet.

## Memory

See [`heap.md`](heap.md). The NimBLE stack (≈ 64 KB) is shut down completely while an HTTPS request
or an OTA update runs and started again afterwards, so the mbedTLS handshake (≈ 55 KB peak) always
finds enough heap — essential on the ESP32-C3.

## Concurrency rules

- Web handlers run in the AsyncTCP task. They only set flags/requests (`std::atomic` or protected by a
  lock); BLE, uploads and reboots are executed by the loop task.
- The firmware upload is the exception (data arrives in the AsyncTCP task): every use of `Update`
  and the upload state is serialised with a mutex shared with the stall watchdog in `ota::loop()`.
- API routes are registered with exact URI matching; the library default would let `/api/persons`
  also handle `/api/persons/check`.
