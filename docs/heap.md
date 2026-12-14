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

Wi-Fi costs ≈ 65 KB, NimBLE ≈ 64 KB, web server + tasks ≈ 14 KB. About 55 KB contiguous remain
for TLS (handshake ≈ 40 KB), which is why BLE scanning is paused during uploads. Still to measure:
station mode with NTP, during a BLE session, during an HTTPS upload, and after 24 h.
