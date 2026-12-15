# Medisana BS44x BLE protocol

This document summarises the Bluetooth LE protocol of the Medisana BS410 / BS430 / BS440 / BS444
body-composition scales as used by ScaleBridge32. Every statement is backed by one of the sources
below. Where the sources disagree or are silent, this is marked **(assumption)** and must be verified
on real hardware.

## Sources

| Id | Source | Licence | Version used |
|---|---|---|---|
| **[K]** | keptenkurk/BS440 – `BS440.py` (Python, Raspberry Pi) <https://github.com/keptenkurk/BS440> | MIT | commit `349287e11946856768e10d221158c28636bd3b48` (2023-07-17) |
| **[K-ini]** | keptenkurk/BS440 – `BS440.example.ini` | MIT | same commit |
| **[O]** | oliexdev/openScale – `MedisanaBs44xHandler.kt` <https://github.com/oliexdev/openScale> | GPL-3.0 | commit `3b044f2b394add1864555a0838130fad7ad83a49` (2026-12-12) |

**Licensing note:** ScaleBridge32 contains an independent implementation written from the protocol
facts below (UUIDs, byte offsets, scaling factors). No source code from [O] (GPL-3.0) or [K] was
copied or translated. Protocol facts as such are not copyrightable. The example byte strings used in
the unit tests are taken from the documentation comment in [K] (MIT), which is attributed here.

## GATT layout

All UUIDs are 16-bit UUIDs on the Bluetooth base UUID `0000xxxx-0000-1000-8000-00805f9b34fb`.

| Item | UUID | Properties | Content | Source |
|---|---|---|---|---|
| Service | `0x78B2` | – | primary service of the scale | [O] L33 |
| Weight | `0x8A21` | indicate | weight, timestamp, person | [K] L15, L31; [O] L34 |
| Body ("feature") | `0x8A22` | indicate | timestamp, person, kcal, fat, water, muscle, bone | [K] L16, L32; [O] L35 |
| Command | `0x8A81` | write (with response) | time-sync / trigger command | [K] L17, L413-418; [O] L36, L96 |
| Person ("custom5") | `0x8A82` | indicate | person profile | [K] L14, L30; [O] L37 (optional, ignored there) |

Indications are enabled by writing `0x0002` (bytes `02 00`) to the CCCD of each characteristic
[K] L34-35. [K] subscribes to weight, body and person [K] L394-401; [O] to body, weight and person
[O] L84-86.

## Session flow

1. The scale only advertises for a short time after a **complete** weighing: barefoot, assigned to
   a user profile, with body composition measured. A weight-only reading (socks, no profile) is not
   transmitted at all (observed on a BS444, 2026-12). Display: Bluetooth symbol blinking = advertising,
   steady = connected / transmitting. [K] waits for an advertisement with
   the configured device name, then connects [K] L242-274, L367-368.
2. Subscribe to indications on weight, body and person (see above).
3. Write the **time-sync command** to `0x8A81`: `0x02` followed by the current time as a 32-bit
   little-endian integer in the scale's epoch (see below) [K] L406-418; [O] L88-96.
4. The scale then sends its stored history: per [K] L41-46 and L410-411 the last 30 measurements of the
   user, as indications on weight and body. [K] simply waits 30 s and then disconnects [K] L424-427.
   [O] pairs each weight indication with the following body indication [O] L52-53, L106-112.
5. Disconnect. The scale's RTC has been set by step 3 [K] L408.

ScaleBridge32 does not wait a fixed 30 s but ends the session after an idle period without new
indications (**assumption**, tuned on hardware), with a hard upper limit.

## Record layouts

All multi-byte values are little-endian [K] L110, L146 (`<` in `struct.unpack`); [O] L218-229.

### Person (`0x8A82`) – [K] L54-85

| Byte | Meaning |
|---|---|
| 0 | `0x84` = valid record marker |
| 1 | – |
| 2 | person / user slot 1..8 |
| 3 | – |
| 4 | gender: 1 = male, 2 = female |
| 5 | age in years |
| 6 | body height in cm |
| 7 | – |
| 8 | activity level: 0 = normal, 3 = high |

### Weight (`0x8A21`) – [K] L88-118, [O] L118-133

| Byte | Meaning |
|---|---|
| 0 | `0x1D` = valid record marker [K] L112 |
| 1-2 | weight, uint16, unit 10 g (divide by 100 → kg) [K] L113-115; [O] L124-125 |
| 3-4 | – |
| 5-8 | timestamp, uint32, scale epoch [K] L99-116; [O] L127 |
| 9-12 | – |
| 13 | person 1..8 [K] L107, L117 |

### Body (`0x8A22`) – [K] L121-158, [O] L135-151

| Byte | Meaning |
|---|---|
| 0 | `0x6F` = valid record marker [K] L148 |
| 1-4 | timestamp, uint32, scale epoch (same value as the matching weight record) |
| 5 | person 1..8 |
| 6-7 | kcal, uint16 [K] L151 (no mask applied in [K]) |
| 8-9 | body fat, % × 10, lower 12 bits [K] L154; [O] L142, L148-150 |
| 10-11 | total body water, % × 10, lower 12 bits [K] L155; [O] L143 |
| 12-13 | muscle, % × 10, lower 12 bits [K] L156; [O] L144 |
| 14-15 | **bone mass in kg** × 10, lower 12 bits [K] L157 ("bone weight"); [O] L145 (`Kg(...)`) |

[K] L144 notes that the upper nibble of these fields is `0xF`; both sources mask with `0x0FFF`.

**Missing values (assumption):** when no impedance measurement was possible (e.g. shoes on), the
body fields are expected to be `0` or `0xFFF`. ScaleBridge32 treats both as "not delivered" and
additionally drops values outside plausible ranges (fat 1-75 %, water 20-80 %, muscle 10-75 %,
bone 0.5-8 kg).

### Example bytes – from [K] L44-46

```
person: 84 53 02 80 01 34 b6 e0 00 ...      → person 2, male, 52 y, 182 cm, activity normal
weight: 1d 8c 1e 00 fe 6e 0a a0 56 45 11 00 ff 02 09 00 00 00 00
                                            → 78.20 kg, raw time 0x56A00A6E, person 2
body:   6f 6e 0a a0 56 02 44 0a b8 f0 7f f2 6b f1 1e f0 00 00 00
                                            → raw time 0x56A00A6E, person 2, 2628 kcal,
                                              fat 18.4 %, water 63.9 %, muscle 36.3 %, bone 3.0 kg
```

The raw time `0x56A00A6E` = 1 453 329 006 is 2016-01-20 when read as Unix time, i.e. this sample
comes from a Unix-epoch scale.

## Timestamp epoch

| Model | Epoch | Source |
|---|---|---|
| BS410 | seconds since 2010-01-01 00:00 UTC (offset 1 262 304 000) | [K] L341-345 |
| BS444 | seconds since 2010-01-01 | [K] L346-350; [O] L48 |
| BS440 | Unix | [K] L351-353 (default branch) |
| BS430 | Unix | [O] L47 |
| others | unknown → auto-detect | [O] L49, L153-203 |

[O] detects the epoch at runtime by choosing the interpretation that lies within ±90 days of now and
persists it per device [O] L154-203.

**ScaleBridge32 approach:** the plausible date range is *2015-01-01 … now + 2 days* (or 2015 … 2040
before NTP sync). For any date in that range the two interpretations cannot both be plausible:
a Unix timestamp of a 2015-2040 date is ≥ 1.42 × 10⁹, whereas a 2010-epoch value for the same dates
is ≤ 0.95 × 10⁹. ScaleBridge32 therefore classifies each received timestamp; this also works for
history records that are months old, where a ±90-day window would fail. The detected epoch is
persisted. The setting can be forced to *Unix* or *2010* in the web UI.

The time-sync command has to be written **before** any record is received, so the epoch must be known
up front. Order of precedence: configured value → persisted detection → model guess from the
advertised name (see below) → 2010 (BS444 default). If the detection later disagrees, the corrected
epoch is used for the next sync. A wrong sync sets the scale's clock wrongly (e.g. to 2056) until the
next correct sync; the timestamps of such records are still recognised as implausible and skipped.

## Advertising / discovery

- [K-ini] shows a device name of the form `0202B6` + the MAC address in reversed byte order
  (`ble_address: aa:bb:cc:11:22:33`, `device_name: 0202B6332211CCBBAA`).
- [O] L62-75: names starting with `013197`, `013198`, `0202B6` → BS444/BS440 (2010 epoch);
  `0203B` → BS430 (Unix epoch); otherwise the service UUID `0x78B2` in the advertisement identifies a
  BS44x.
- [K] L341-353 uses a *public* address for BS410/BS444 and a *random* address for other models.

ScaleBridge32 matches, in this order: configured MAC address; during discovery: advertised service
`0x78B2` or one of the name prefixes above.

## Runalyze mapping

| Scale | Runalyze field | Conversion |
|---|---|---|
| timestamp (UTC) | `date_time` | ISO 8601 / RFC 3339 local time with offset, `YYYY-MM-DDTHH:MM:SS+01:00` |
| weight kg | `weight` | – |
| fat % | `fat_percentage` | – |
| water % | `water_percentage` | – |
| muscle % | `muscle_percentage` | – |
| bone kg | `bone_percentage` | bone kg ÷ weight kg × 100, rounded to 0.1 |
| kcal | – | not sent (no Runalyze field), logged only |

See [`runalyze-api.md`](runalyze-api.md) for the Runalyze API itself.
