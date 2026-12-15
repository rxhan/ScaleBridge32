# Memory budget

Static RAM is reported by the linker (`pio run`), free heap at runtime by the
firmware (`heap [...]` log lines: `free`, `min` = low-water mark, `largest` = largest block).

## Static footprint per phase (linker, `.data` + `.bss`)

| Phase | esp32 | esp32c3 | esp32s3 | Flash (esp32 / c3 / s3) |
|---|---|---|---|---|
| 1 – skeleton | 34 168 B | 32 548 B | 24 740 B | 457 KB / 492 KB / 472 KB |
| 3 – + NimBLE, Wi-Fi, NTP, config | 69 784 B | 56 332 B | 65 296 B | 1 307 KB / 1 365 KB / 1 241 KB |
| 4 – + HTTPS client, queue | 71 412 B | 57 916 B | 66 880 B | 1 495 KB / 1 563 KB / 1 424 KB |
| 5 – + web UI (AsyncWebServer, 12.7 KB gzip assets) | 71 900 B | 58 388 B | 67 368 B | app image 1 634 KB / 1 746 KB / 1 559 KB (slot 1 920 KB) |

Notes:
- The ESP32-C3 image is the largest (RISC-V code density); 220 KB remain in the OTA slot.
- Classic ESP32: IRAM is nearly full because the precompiled framework enables the PSRAM cache
  workaround, which places parts of newlib (e.g. `strftime`) in IRAM. Avoid `strftime`/`strptime` in
  firmware code. If IRAM overflows again, build `esp32dev` with `custom_sdkconfig` and
  `CONFIG_SPIRAM=n` (WROOM-32 modules have no PSRAM).
- Phase 9 added deep sleep (~1.6 KB IRAM). Also kept out of the classic ESP32 for IRAM: WS2812
  (`rgbLedWrite`, RMT driver ~2.5 KB) and 8/16-bit `std::atomic` read-modify-write (newlib helpers);
  use 32-bit atomics. To find new IRAM users, diff the `.iram0.text` section of two `firmware.map` files.

## Runtime heap (measured on hardware)

To be filled in once boards are available (see TODO.md).

| Situation | esp32 | esp32c3 | esp32s3 |
|---|---|---|---|
| boot | | | |
| after Wi-Fi init | | | |
| after BLE init | | | |
| before BLE connect | | | |
| after BLE session | | | |
| heartbeat (min) | | | |

## Measured on hardware

### ESP32-C3 (QFN32 rev v0.4, 4 MB embedded flash) – 2026-12-14, firmware 0.1.0 (a9fb63c+)

Fresh device after `erase`, setup AP active, no Wi-Fi station, no scale paired.

| Stage | free | min free | largest block |
|---|---:|---:|---:|
| boot | 208 576 | 203 552 | 114 676 |
| after Wi-Fi init (AP) | 143 716 | 143 716 | 114 676 |
| after BLE init | 79 676 | 79 620 | 69 620 |
| setup done (web server) | 65 312 | 65 052 | 55 284 |

Wi-Fi costs ≈ 65 KB, NimBLE ≈ 64 KB, web server + tasks ≈ 14 KB.

### HTTPS to runalyze.com (ESP32-C3, station mode)

The TLS handshake (mbedTLS with 16 KB in + 16 KB out buffers, certificate chain, ECDSA) needs
about **55 KB** at its peak.

| Variant | free before TLS | lowest free during TLS |
|---|---:|---:|
| BLE scan only paused (first version) | 57 892 | **2 852** – almost out of memory |
| NimBLE stack shut down during TLS (current) | 119 752 | ≈ 50 000 |

Since then the BLE stack is fully de-initialised (`NimBLEDevice::deinit(true)`) for every upload,
token check and OTA update and started again afterwards (≈ 0.1 s). 30 consecutive check cycles showed
no leak: free heap stayed at 57–59 KB, BLE discovery worked afterwards.

Still to measure: during a BLE session with the scale, and over 24 h.

## Web UI page load (2026-12-15, ESP32-C3)

| Load | min. free heap | largest block afterwards |
|---|---|---|
| 5 files one after another | 35 856 B | 38 900 B |
| 6 files in parallel (browser) | **852 B** | 25 588 B (too small for TLS) |
| one bundled page + favicon + 3 API calls in parallel, 3× | 8 248 B | 40 948 B |
| then 5 MQTT TLS tests, each after a page load | 5 684 B | 32 756 B (all 5 tests ok) |

The largest block does not recover by itself (still 32 756 B after 2 minutes idle); MQTT TLS had
failed at 31 732 B, because TLS needed two 16.7 KB record buffers.

### mbedTLS send buffer 4 KB (custom_sdkconfig, 2026-12-15, ESP32-C3)

| | 16 KB send buffer | 4 KB send buffer |
|---|---|---|
| heap used by one MQTT TLS session | ~33 KB | ~26 KB |
| largest free block during the session | 14 324 B | 38 900–42 996 B |
| 10 rounds: 2× parallel page load (bundle + 4 API calls) + MQTT TLS test | – | 10/10 ok |
| GitHub update check / Runalyze token check | ok | ok |

Only one contiguous ~16.7 KB block (receive buffer) is needed now. The minimum of 1 116 B in that
test comes from the deliberately harsh 10 parallel connections per round, not from TLS.

The parallel load was the cause of MQTT TLS failing with "SSL - Memory allocation failed" after
the web UI had been opened.

