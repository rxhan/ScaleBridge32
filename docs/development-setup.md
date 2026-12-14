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

## Automated setup

### Linux / macOS

```bash
./scripts/setup-dev.sh            # install everything (asks for your sudo password on Linux)
./scripts/setup-dev.sh --verify   # additionally build a smoke-test for esp32, esp32c3, esp32s3
```

What the script does:

1. Installs `python3`, `python3-venv`, `pipx`, `git`, `gh`, `curl` via apt / dnf / pacman / brew.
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
