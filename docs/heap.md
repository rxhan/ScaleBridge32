# Memory budget

Static RAM is reported by the linker (`pio run`), free heap at runtime by the
firmware (`heap [...]` log lines: `free`, `min` = low-water mark, `largest` = largest block).

## Static footprint per phase (linker, `.data` + `.bss`)

| Phase | esp32 | esp32c3 | esp32s3 | Flash (esp32 / c3 / s3) |
|---|---|---|---|---|
| 1 – skeleton | 34 168 B | 32 548 B | 24 740 B | 457 KB / 492 KB / 472 KB |

## Runtime heap (measured on hardware)

To be filled in once boards are available (see TODO.md).

| Situation | esp32 | esp32c3 | esp32s3 |
|---|---|---|---|
| boot | | | |
