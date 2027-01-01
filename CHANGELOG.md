# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
The firmware version is taken from the `VERSION` file and compiled into the binary.

## [Unreleased]

## [0.2.1] – 2027-01-01

### Added
- System page: note next to *automatisch installieren* on what the device needs at night; the source of the
  updates is now a link to the GitHub repository.
- System page: crash report with time, firmware version and task of the last crash, and a download. Releases
  contain the matching debug symbols (`.elf.gz`). A factory reset erases the report.

### Changed
- Automatic installation always includes the daily check for new versions.

### Fixed
- Automatic updates never ran with a sleep schedule covering 02:00–05:00. The device now remembers a found
  version during deep sleep and wakes up once per night to install it, only if a new version is waiting.
- The daily update check could be skipped when the device was only awake for a short time.
- An update download that is too slow is aborted after 10 minutes.

## [0.2.0] – 2026-12-31

### Added
- Blood pressure monitor **Medisana BW 360 connect** (AOJ-35C, standard Bluetooth Blood Pressure
  Profile): pairing on the *Geräte* page (was *Waage*), assignment of its two users to persons, clock
  check and correction, upload to Runalyze (`metrics/bloodPressure`), MQTT topics
  `<base>/person/<n>/bloodpressure` and `<base>/bloodpressure`, Home Assistant entities, REST API,
  config export/import. Tested with a real monitor (user 1). The Runalyze token additionally needs
  *Health Blood Pressure: Write*; monitor and ESP32 must be active at the same time.

### Changed
- Status page: *Letzte Messungen* lists weighings and blood pressure readings together, newest first.

### Fixed
- Status page: values in the narrow cards (e.g. *Energie*) are no longer squeezed and broken mid-word.
- When everything in the upload buffer waited for a new token, the BLE stack stayed shut down and no
  new measurements were received. BLE now resumes; the upload is retried every hour or after a change.

## [0.1.0] – 2026-12-17

First public release.

### Changed
- TLS: mbedTLS send buffer 4 KB instead of 16 KB (receive stays 16 KB). A TLS connection now needs
  one large contiguous block instead of two; MQTT TLS no longer fails after the web UI was used.
  Build: the framework libraries are rebuilt for this (switching chips takes 7–9 min).
- Docs and scale page: the scale only transmits after a complete measurement (barefoot, user profile,
  body fat); blinking Bluetooth symbol = searching, steady = transmitting.
- Power: in sleep slots the device wakes every 1–24 h (setting, default 6 h, was fixed 24 h) for
  90 s with Wi-Fi on, so the web UI can be reached; the UI explains when the device is reachable and
  asks before saving a plan without awake times ("contact only").
- Web UI: clearer weekly schedule (one bar per day, hour lines), exact input by days and from/to
  time, and a text summary of the awake times.

### Fixed
- Web UI: served as one bundled page. Loading 6 separate files in parallel took the ESP32-C3's free
  heap below 1 KB and fragmented it, so MQTT/HTTPS TLS failed afterwards ("SSL - Memory allocation
  failed"). CSP now allows the inlined blocks by hash.
- Web UI: inline styles were blocked by the CSP on the device (set via `setAttribute`): hour labels of
  the schedule were misplaced, the new schedule bars had no size. Styles are now set via the CSSOM.
- Runalyze: measurements showed up shifted by the UTC offset (1 h in winter, 2 h in summer).
  date_time is now sent as local time with offset (e.g. `2026-12-15T08:10:38+01:00`), like the
  reference client; Runalyze uses the wall-clock part.
- Scale: if the scale is found before the clock is set (right after power-on), the connection is
  kept and the time sync is sent as soon as NTP arrives (up to 20 s); before, the session ended
  without data because the scale only sends its memory after the time sync.
- Log: switching Wi-Fi off for power saving no longer logs a "Wi-Fi disconnected" warning.
- MQTT: crash after a TLS session (PubSubClient kept a pointer to the freed TLS client); clearer TLS
  error message; first connection after saving used the old base topic.
- Upload right after a weighing ran TLS with the BLE stack still up (free heap fell to 148 bytes on the
  ESP32-C3): the stack is now shut down during the post-session cooldown when an upload is waiting.
- A second firmware update right after an update could overwrite the last confirmed firmware; updates
  are now refused until the running image has confirmed itself.
- Token status showed the raw (chunk-encoded) response body after a successful upload.
- Firmware update over the web could crash the device (race between upload task and stall watchdog).
- "Test token" and "Send test measurement" did nothing: `/api/persons` swallowed its sub-routes.
- HTTPS left only ~3 KB free heap on the ESP32-C3; the BLE stack is now shut down during uploads.
- Wi-Fi reconnect raced with the driver's auto-reconnect after a disconnect.
- Setup access point name was not derived from the device MAC reliably.
- Five misleading error lines on a fresh device; reset reason "usb" reported as "unknown".
- Web UI: nested elements rendered as text, invalid hostname pattern, layout of value lists.

### Added
- WLAN page: fixed IP address (address, subnet mask, gateway) or DHCP, own DNS servers (also with
  DHCP), up to three NTP servers. Safety net: if a fixed address gets neither an NTP sync nor a web
  request within 3 minutes, DHCP is used until the next restart. The network details moved from
  *System* to *WLAN* (`GET /api/wifi`); the settings are part of export/import.
- Power saving (optional): weekly sleep schedule in 15-minute slots with deep sleep, Wi-Fi only when
  needed (5 min after boot and after web UI use), wake-up by a contact on a GPIO, status LED modes.
- MQTT (optional) with verified TLS (public CAs or own CA), authentication, retained state and
  measurements, Home Assistant discovery.
- REST API `/api/v1` with a write-once API key (status, measurements, retry upload, reboot).
- Firmware updates from GitHub releases: daily check (optional), install with one click, optional
  automatic install at night; verified by chip, size and SHA-256 (`ota.json` in every release);
  rolled-back versions are not installed automatically again.
- System page: hardware, software, memory, storage and network details (chip revision, CPU, flash,
  temperature, MACs, IDF/Arduino versions, boot count, heap, LittleFS/NVS usage, Wi-Fi details).
- Scale search shows device details (address type, vendor from company ID / OUI, services, appearance,
  TX power, packets, raw advertising and scan response data) with an optional online OUI lookup.
- README, German user guide, architecture documentation with diagrams, contributing guide.
- GitHub Actions for CI (unit tests, all chips) and tagged releases with app and factory images.
- Browser-based web installer (ESP Web Tools) published to GitHub Pages.
- Issue templates for bugs and new scale models; UI mock server for development.
- Development environment setup scripts and documentation.
- PlatformIO project for ESP32, ESP32-C3 and ESP32-S3 (pioarduino / Arduino-ESP32 3.3.13).
- 4 MB partition table with two OTA slots, LittleFS and core dump partition.
- Logger with serial output and in-RAM ring buffer, boot banner, heap reporting.
- BS44x protocol documentation with sources, parser, epoch detection, session merger.
- Runalyze bodyComposition JSON builder; native unit tests.
- NVS configuration (settings, write-only tokens, state), Wi-Fi station, NTP, mDNS.
- BLE client for BS44x scales (NimBLE): scan, auto-adopt, connect, time sync, history download.
- Runalyze upload over verified HTTPS, persistent offline queue (100 entries) with backoff, token check.
- Web UI (German): setup wizard with captive portal, status, Wi-Fi, scale pairing, Runalyze persons and tokens,
  system settings, configuration export/import, factory reset, live log via Server-Sent Events.
- Admin password protection with session cookies, login throttling and CSRF header check.
- OTA update via web UI with image validation (chip, image type, size) and automatic rollback
  if the new firmware does not run stable; ArduinoOTA development environments.

[Unreleased]: https://github.com/rxhan/ScaleBridge32/compare/v0.2.1...HEAD
[0.2.1]: https://github.com/rxhan/ScaleBridge32/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/rxhan/ScaleBridge32/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/rxhan/ScaleBridge32/releases/tag/v0.1.0
