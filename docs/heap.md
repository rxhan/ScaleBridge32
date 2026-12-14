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
