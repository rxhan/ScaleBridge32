# Security policy

## Supported versions

Only the latest release receives fixes. Devices with the GitHub update check enabled are offered
new versions automatically.

| Version | Supported |
|---|---|
| latest release | yes |
| older releases | no – please update |

## Reporting a vulnerability

Please **do not** open a public issue for security problems.

Report them privately via GitHub: **Security → Report a vulnerability** in this repository
(<https://github.com/rxhan/ScaleBridge32/security/advisories/new>).

Helpful details: firmware version and chip (shown under *System*), steps to reproduce, and the
impact you expect (e.g. access to the web UI without the admin password, leak of the Runalyze
token or Wi-Fi credentials, firmware update bypass).

You can expect a first answer within a week. Fixes are published as a new release; the advisory
is made public once the release is out.

## Scope

In scope: the firmware, the web UI, the update mechanism (OTA upload, GitHub releases,
`ota.json`), the release workflow and the web installer.

Out of scope:

- the scale's own Bluetooth protocol (defined by the scale, without pairing or encryption),
- plain HTTP on the local network (by design, see the security notes in
  [docs/architecture.md](docs/architecture.md)); do not expose the device to the internet,
- attacks that need physical access to the board (USB flashing, reading the flash).
