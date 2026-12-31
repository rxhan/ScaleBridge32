# Runalyze Personal API – what ScaleBridge32 uses

ScaleBridge32 is not affiliated with Runalyze. This page records what the firmware relies on and
where the information comes from.

## Sources

- The official documentation URL `https://runalyze.com/doc/personal` returned **HTTP 404** on 2026-12-14
  (also `/doc`, `/api/v1/doc`). The information below was therefore cross-checked against:
- **[G]** lildude/runalyze (Go client, MIT), `bodycomposition.go` and `client.go`,
  commit `7ba6991e41d7bf3fe19b37401ab8dce8a67b3577`.
- **[P]** Probing the live endpoint without a valid token (2026-12-14), see below.
- Runalyze forum thread on posting body composition: <https://forum.runalyze.com/viewtopic.php?t=2239>.

## Endpoint

| | |
|---|---|
| URL | `https://runalyze.com/api/v1/metrics/bodyComposition` [G] `client.go` `BaseURLV1` + `bodycomposition.go` |
| Methods | `GET`, `POST` (`OPTIONS` → `allow: GET, POST`) [P] |
| Auth | HTTP header `token: <personal API token>` [G] `client.go` L70 |
| Content type | `application/json` [G] |
| Invalid token | `401`, body `{"message":"No valid token"}` [P] |

Tokens are created under *Settings → Personal API* in Runalyze and carry an expiry date. When a
token expires, uploads return 401; the web UI then shows the token as invalid and the queued
measurements of that person are kept until a new token is stored.

Blood pressure uses the same scheme at `https://runalyze.com/api/v1/metrics/bloodPressure` (field names
from [G] `bloodpressure.go`; `allow: GET, POST` and 401 without a token probed on 2026-12-30):
`date_time`, `systolic`, `diastolic` (mmHg, integers), `heart_rate` (optional). It needs its own write
permission; a 403 there pauses only the blood pressure uploads of that person. Verified with a real token on
2026-12-31: 403 without the permission, 201 with it, values and times stored correctly.

## Request body (POST)

Field names from [G] `bodycomposition.go`:

| Field | Type | Sent by ScaleBridge32 |
|---|---|---|
| `date_time` | RFC 3339 / ISO 8601 date-time | always, local time with UTC offset, e.g. `2026-12-14T07:12:03+01:00` |
| `weight` | number, kg | always, 2 decimals (scale resolution 10 g) |
| `fat_percentage` | number, % | if delivered by the scale |
| `water_percentage` | number, % | if delivered |
| `muscle_percentage` | number, % | if delivered |
| `bone_percentage` | number, % | if delivered; **converted** from the scale's bone mass in kg: `bone_kg / weight_kg × 100`, 1 decimal |

kcal (basal metabolic rate) from the scale has no matching field and is not sent.

## Error handling in the firmware

| Response | Classification | Action |
|---|---|---|
| 2xx | ok | remove from queue |
| 401 / 403 | token invalid/expired | keep in queue, mark token invalid, skip this person until the token changes |
| 429 | rate limited | retry with backoff |
| other 4xx | rejected | drop the measurement, log error |
| 5xx | server error | retry with backoff |
| no response / TLS / DNS | network | retry with backoff |

Backoff: 30 s, 60 s, 2 min … capped at 1 h. Between successful uploads the firmware waits 1 s.

**Token health check:** `GET` on the same endpoint. Only the status code is evaluated; the body
(a possibly long list) is not read beyond 160 bytes.

**Duplicates:** if a POST succeeds on the server but the response is lost (timeout), the measurement
is sent again on retry. Whether Runalyze de-duplicates identical `date_time` values is not documented.

## TLS

The certificate chain of `runalyze.com` (2026-12-14): leaf → *Google Trust Services WE1* →
*GTS Root R4* (cross-signed by *GlobalSign Root CA*). Both roots are contained in the ESP-IDF
x509 certificate bundle (`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`), which the firmware uses via
`NetworkClientSecure::useBuiltinCACertBundle()`. No pinning, no `setInsecure()`.

## Token permissions

The Personal API token form offers per-area permissions (Health Weight, Sleep, HRV, Activity, …).
Body composition belongs to **Health Weight**:

| Permission | Used by |
|---|---|
| Health Weight: Write | `POST /api/v1/metrics/bodyComposition` (every upload, test upload) |
| Health Weight: Read | `GET /api/v1/metrics/bodyComposition` (*Test token*) |
| Health Blood Pressure: Write | `POST /api/v1/metrics/bloodPressure` (only with a blood pressure monitor) |

The mapping is not documented by Runalyze. Confirmed on 2026-12-14 with a real token that has only
*Health Weight: Read + Write*: token check `GET` → 200, upload `POST` → 201 with the created entry
(`{"id":…,"date_time":"…+00:00","weight":…}`); the response is chunk-encoded.
Runalyze keeps only the wall-clock part of `date_time` (the zone is dropped and shown as `+00:00`):
a UTC time with `Z` appeared one hour early in CET (found 2026-12-15). The firmware therefore sends
local time with offset, like the Go reference client; the log shows the stored value
(`upload … HTTP 201 (ok) stored as …`). Response handling:

| HTTP | Meaning | Firmware reaction |
|---|---|---|
| 401 `No valid token` | token unknown, revoked or expired (verified) | state *invalid*, uploads of this person paused until a new token is stored |
| 403 on the check (GET) | token valid, read permission missing | state *noRead*, warning only, uploads continue |
| 403 on an upload (POST) | write permission missing | state *noWrite*, uploads of this person paused until a new token is stored |
