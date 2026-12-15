# Development setup

This document describes how to reproduce the ScaleBridge32 build environment.

## Requirements

| Tool | Purpose | Install |
|---|---|---|
| Python ≥ 3.10 incl. `venv` | runtime for PlatformIO | system package (`python3`, `python3-venv`) |
| pipx | isolated install of CLI tools | `apt install pipx` / `brew install pipx` / `python -m pip install --user pipx` |
| PlatformIO Core (CLI) | build, flash, test | `pipx install platformio` |
| Git | version control | system package |
| GitHub CLI (`gh`) | releases, repo management | system package / `winget install GitHub.cli` |
| Host C/C++ compiler (gcc/g++) | native unit tests (`pio test -e native`) | `build-essential` / Xcode CLT / MSYS2 MinGW |
| clang-format | code formatting (`.clang-format`) | system package |

## Automated setup

### Linux / macOS

```bash
./scripts/setup-dev.sh            # install everything (asks for your sudo password on Linux)
./scripts/setup-dev.sh --verify   # additionally build a smoke-test for esp32, esp32c3, esp32s3
```

What the script does:

1. Installs `python3`, `python3-venv`, `pipx`, `git`, `gh`, `curl`, a host C++ compiler and `clang-format` via apt / dnf / pacman / brew.
   Note for Debian/Ubuntu: without `python3-venv` (`ensurepip`), neither pipx nor the
   PlatformIO installer work.
2. `pipx install platformio` (or `pipx upgrade` if it is already installed). `pio` lands in `~/.local/bin`.
3. **Linux only:** installs the official PlatformIO udev rules to
   `/etc/udev/rules.d/99-platformio-udev.rules`, reloads udev and adds the user to
   `dialout` (Debian/Ubuntu), `uucp` (Arch) and `plugdev` where those groups exist.
   **Log out and back in afterwards** so the group change takes effect.
4. Optional `--verify`: builds a minimal Arduino sketch for all three chips and runs `pio device list`.

### Windows

```powershell
powershell -ExecutionPolicy Bypass -File scripts\setup-dev.ps1 -Verify
```

Installs Python, Git and gh via `winget`, then pipx and PlatformIO.
For native unit tests on Windows install a MinGW-w64 gcc (e.g. `winget install -e --id BrechtSanders.WinLibs.POSIX.UCRT`) and make sure `g++` is on the PATH.

## USB drivers

| Board | USB interface | Driver |
|---|---|---|
| ESP32 (classic) DevKitC / WROOM-32 | CP210x or CH340 USB-UART chip | Linux: in kernel. Windows/macOS: [CP210x](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) / [CH340](https://www.wch-ic.com/downloads/CH341SER_EXE.html) |
| ESP32-C3 SuperMini / DevKitM-1 (native USB) | USB-Serial/JTAG (VID 303a) | none needed |
| ESP32-S3 DevKitC-1 | "USB" port: native USB; "UART" port: CP210x/CH343 | native: none; UART: see above |

Linux device names: USB-UART chips → `/dev/ttyUSB*`, native USB → `/dev/ttyACM*`.

If a board cannot be flashed: hold **BOOT**, tap **RESET** (EN), release BOOT, then upload.

## Platform choice: pioarduino instead of the official `espressif32` platform

The official PlatformIO platform `platformio/espressif32` stopped tracking Arduino-ESP32 at the 2.0.x line
(ESP-IDF 4.4). Arduino-ESP32 3.x (ESP-IDF 5.x) brings, among other things, a current NimBLE stack,
a maintained `esp_https_ota`/rollback path, the ESP x509 certificate bundle in the Arduino `NetworkClientSecure`
and current fixes for the ESP32-C3/S3. The community fork **pioarduino**
(<https://github.com/pioarduino/platform-espressif32>) is maintained by Espressif contributors and ships
Arduino-ESP32 3.x. We therefore pin:

```ini
platform = https://github.com/pioarduino/platform-espressif32/releases/download/<version>/platform-espressif32.zip
```

The project `platformio.ini` pins an exact release (not `stable`) so builds are reproducible.

### Why Arduino-ESP32 3.3.x and not 4.0

pioarduino offered two current lines in December 2026: `61.04.00` (Arduino-ESP32 4.0.0 / ESP-IDF 6.1,
released 2026-11-19) and `55.03.313` (Arduino-ESP32 3.3.13 / ESP-IDF 5.5, released 2026-11-17).
A test build with all project libraries (NimBLE-Arduino 2.6, ESPAsyncWebServer 3.12, AsyncTCP 3.6,
ArduinoJson 7.4) on the ESP32-C3 compiled on both, but:

| | 3.3.13 | 4.0.0 |
|---|---|---|
| Flash (same sketch) | 1 494 415 B | 1 554 669 B (+60 KB) |
| Static RAM | 47 244 B | 49 280 B (+2 KB) |
| Maturity | 13th patch release of 3.3 | 4 weeks old major release |

We therefore use **55.03.313**. Moving to 4.x later only requires changing `[common] platform`.

Both lines enable `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, the full ESP x509 certificate bundle
(`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`) and core dumps to flash in the precompiled sdkconfig,
which the firmware relies on (OTA rollback, TLS verification, `coredump` partition).

## Library choices

| Purpose | Library | Reason |
|---|---|---|
| BLE | NimBLE-Arduino 2.6 | ~50 % less RAM than Bluedroid; on C3/S3 the framework already ships NimBLE |
| Web server | ESPAsyncWebServer 3.12 + AsyncTCP 3.6 (ESP32Async org, maintained fork) | built-in Server-Sent Events for the live log, streaming multipart upload for OTA without blocking the main loop; costs one extra task (stack reduced to 8 KB via `CONFIG_ASYNC_TCP_STACK_SIZE`). The synchronous `WebServer` from the core would save that task but needs polling from `loop()`, which stalls during BLE connections and TLS uploads, and has no SSE support. |
| JSON | ArduinoJson 7.4 | config import/export and web API |

## Verification log

Reference machine (2026-12-14): Debian GNU/Linux 13 (trixie), x86_64.

| Component | Version |
|---|---|
| Python | 3.13.5 |
| pipx | 1.7.1 |
| PlatformIO Core | 6.2.0 |
| pioarduino platform `espressif32` | 61.04.00 (`stable` at that date) |
| framework-arduinoespressif32 | 4.0.0 |
| ESP-IDF libs (framework-arduinoespressif32-libs) | 6.1.1 |
| Git | 2.47.3 |
| gh | 2.46.0 (Debian package) |

Smoke test (empty Arduino sketch with `Serial`), first build including toolchain download:

| Env | Board | Result | RAM (static) | Flash |
|---|---|---|---|---|
| esp32 | esp32dev | SUCCESS | see Phase 1 | |
| esp32c3 | esp32-c3-devkitm-1 | SUCCESS | see Phase 1 | |
| esp32s3 | esp32-s3-devkitc-1 | SUCCESS | 22 112 B / 327 680 B | 286 061 B |

### Pitfalls found during setup

- **Do not run `setup-dev.sh` as root** (e.g. in a `su` shell): pipx would install PlatformIO into
  `/root/.local`, and `/usr/sbin` is missing from the PATH. The script now refuses to run as root.
- Debian ships no `ensurepip` without `python3-venv`.
- Debian's `gh` package (2.46) is sufficient. A newer version is available from GitHub's own apt repo:
  <https://github.com/cli/cli/blob/trunk/docs/install_linux.md>.

## BLE lookup tables (`web/btdata.js`)

The device details of the scale search use a small, curated table of company IDs, 16-bit service
UUIDs, appearance categories and OUIs. It is generated and committed; regenerate it after updating the
vendor lists in `scripts/gen_bt_tables.py`:

```bash
mkdir -p /tmp/btsrc && cd /tmp/btsrc
B=https://bitbucket.org/bluetooth-SIG/public/raw/main/assigned_numbers
curl -fsSLO $B/company_identifiers/company_identifiers.yaml -O $B/uuids/service_uuids.yaml \
     -O $B/uuids/member_uuids.yaml -O $B/core/appearance_values.yaml
curl -fsSL -A "Mozilla/5.0" -o oui.csv https://standards-oui.ieee.org/oui/oui.csv
cd - && python3 scripts/gen_bt_tables.py --sig /tmp/btsrc --oui /tmp/btsrc/oui.csv
node scripts/test_btinfo.js
```

The SIG lists are marked proprietary, therefore only a selection is exported – do not commit the
full registries.

## Custom sdkconfig (mbedTLS buffers) and build times

`platformio.ini` sets `custom_sdkconfig` (mbedTLS send buffer 4 KB instead of 16 KB, see
[heap.md](heap.md)). pioarduino then rebuilds the Arduino framework libraries from ESP-IDF sources
(first time: download of `framework-espidf`, ~1 GB). It keeps only **one** custom configuration per
project (`sdkconfig.defaults`, checksum includes the chip), so:

| Build | Time (this VM) |
|---|---|
| same environment again | ~1 min (as without custom sdkconfig) |
| switching chip (esp32 ↔ esp32c3 ↔ esp32s3) | 7–9 min (libraries rebuilt) |
| `pio run` for all three | ~25 min |

During development build only the chip you test (`pio run -e esp32c3`). Generated files
(`sdkconfig.*`, `managed_components/`, `.dummy/`) are git-ignored. CI caches `~/.platformio` and
`sdkconfig.defaults` per environment.

