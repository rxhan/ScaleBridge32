# BLE protocol: Medisana BW 360 connect (blood pressure)

The BW 360 connect (article 51076, type **AOJ-35C**, advertised name `AOJ-35C`) uses the standard
Bluetooth SIG **Blood Pressure Profile**. No pairing/bonding is needed.

## Sources

- **[P12]** Capture and description of a real BW 360 connect:
  [bkbilly/medisanabp_ble pull request 12](https://github.com/bkbilly/medisanabp_ble/pull/12)
- **[M]** [michelnet/homeassistant-medisana-ble](https://github.com/michelnet/homeassistant-medisana-ble)
  (MIT), commit `7470d02`: model identifiers, advertising signatures
- Bluetooth SIG: Blood Pressure Service, Current Time Service, GATT Specification Supplement

Own implementation (`src/scale/bloodpressure.*`), no code was copied.

> **Status:** decoder tested against the published captures; pairing, transfer and
> record times confirmed with a real monitor (user 1, 2026-12-31). Other monitors with service `0x1810` may work, but some (e.g. BU 572) require pairing,
> which is not implemented.

## GATT

| Service | Characteristic | Use |
|---|---|---|
| `0x1810` Blood Pressure | `0x2A35` Blood Pressure Measurement (indicate) | the records |
| `0x1805` Current Time | `0x2A2B` Current Time (read/write) | read and set the clock |
| `0x180F` Battery | `0x2A19` Battery Level (read, optional) | shown in the UI |

## Record (`0x2A35`), 19 bytes

Example `1e 9200 5800 6b00 ea0701080d2a28 4b00 00 0000`:

| Offset | Field | Example |
|---|---|---|
| 0 | flags: bit 0 kPa, 1 time, 2 pulse, 3 user, 4 status | `1e` |
| 1 | systolic (SFLOAT) | 146 mmHg |
| 3 | diastolic (SFLOAT) | 88 mmHg |
| 5 | mean arterial pressure (SFLOAT, ignored) | 107 |
| 7 | date/time: year LE, month, day, h, m, s – local time, no zone | 2026-01-08 13:42:40 |
| 14 | pulse (SFLOAT) | 75 |
| 16 | user: 0 = user 1, 1 = user 2 | user 1 |
| 17 | status: bit 0 movement, 1 cuff loose, 2 irregular pulse, 3–4 pulse range, 5 position | 0 |

## Behaviour [P12]

- The monitor advertises for a short time after each measurement.
- After subscribing it replays **all records it has not sent yet**, about one per second, grouped by user,
  oldest first (memory: 2 × 199). After a complete transfer it only sends new ones.
- The clock is often wrong, e.g. after a battery change.

## What the firmware does

1. Connects only to the configured address (never automatically: health data of a neighbour) and only
   when its own clock is valid. Until then the records stay in the monitor.
2. Reads the monitor's clock, sets it to local time if it is off by more than 60 s, and only then
   subscribes: if the clock cannot be read, the records stay in the monitor. ([P12] subscribes first.)
3. Ends the session 5 s after the last record, after 15 s without any, or after 8 minutes.
4. Dates the records:
   - clock was right → its local time is converted with the configured time zone
   - clock was wrong → *now − (monitor clock − record time)*: the age is right even if the clock is not
   - record later than the wrong clock → taken before the clock was reset, its own time is used
   - no plausible time (in the future, before 2015) → dropped with a warning in the log
5. Maps user 1/2 to a person, drops what was handed over before (per person, independent of weighings)
   and at the first contact everything older than the *backfill* setting. One session keeps the newest
   128 records and hands over the newest 64.
