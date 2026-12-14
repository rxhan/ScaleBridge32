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
  end
  subgraph async["AsyncTCP task"]
    WEB["web/server<br/>JSON API · SSE · static UI"]
  end
  NIM["NimBLE host task"] -- "indications → FreeRTOS queue" --> BLE
  BLE --> SES -- "measurements" --> UP
  UP <--> Q[("storage/upload_queue<br/>LittleFS ring buffer")]
  UP --> CLI -- "POST bodyComposition" --> RZ(("runalyze.com"))
  WEB -- "flags / requests" --> UP
  WEB -- "flags" --> NET
  WEB -- "flags" --> BLE
  WEB -- "upload chunks" --> OTA
  CFG[("config<br/>NVS: settings · tokens · state")] --- BLE & UP & WEB & NET
  LOG["system/log<br/>ring buffer"] -- "SSE" --> WEB
```

| Directory | Content | Hardware-independent |
|---|---|---|
| `src/scale/` | BS44x frame parser, epoch detection, session merger, `Measurement` | yes (native tests) |
| `src/runalyze/payload.*` | JSON body for Runalyze | yes (native tests) |
| `src/runalyze/client.*`, `uploader.*` | HTTPS client, upload worker | no |
| `src/ble/` | NimBLE central | no |
| `src/net/` | Wi-Fi station, setup AP + captive DNS, mDNS, NTP | no |
| `src/storage/` | persistent upload queue (LittleFS) | no |
| `src/config/` | NVS-backed settings, write-only tokens, runtime state | no |
| `src/web/` | ESPAsyncWebServer API, SSE log, embedded UI | no |
| `src/system/` | logger, heap/sysinfo, version, OTA/rollback | no |
| `web/` | UI sources (HTML/CSS/JS), gzip-embedded at build time | – |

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

## Security notes

- Admin password: salted SHA-256 in NVS; sessions are random 128-bit tokens in RAM (4 slots,
  7 days idle timeout) sent as `HttpOnly; SameSite=Strict` cookie.
- Every non-GET API call needs the header `X-SB32` (CSRF protection); login attempts are throttled
  exponentially (2 s … 64 s).
- Runalyze tokens are write-only: no API returns them (except an explicit export with secrets);
  they are never logged.
- TLS to Runalyze is verified against the ESP x509 certificate bundle.
- The UI is served with a strict Content-Security-Policy (no inline scripts or styles).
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
