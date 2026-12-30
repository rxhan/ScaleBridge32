# MQTT, Home Assistant and REST API

Both are optional and off by default. Settings: web UI → **MQTT & API**.

## MQTT

| Topic | Retained | Content |
|---|---|---|
| `<base>/availability` | yes | `online` / `offline` – only with a persistent connection (no TLS) |
| `<base>/state` | yes | device state, see below |
| `<base>/person/<n>` | yes | latest measurement of scale user *n* (1–8) |
| `<base>/measurement` | no | every new weighing (one message each) |
| `<base>/person/<n>/bloodpressure` | yes | latest blood pressure reading of person *n* |
| `<base>/bloodpressure` | no | every new blood pressure reading |

`<base>` defaults to `scalebridge32`. Only users marked *active* on the Runalyze page are published
(with or without a Runalyze token).

Measurement (`<base>/person/1`, `<base>/measurement`); fields the scale did not deliver are omitted:

```json
{"person":1,"name":"Anna","time":"2026-12-14T19:27:26Z","timestamp":1797276446,
 "weight":100.80,"fat":28.2,"water":54.8,"muscle":34.6,"bone":3.6,"kcal":3239}
```

Blood pressure (`pulse` is omitted if not delivered):

```json
{"person":1,"name":"Anna","time":"2026-12-30T07:12:03Z","timestamp":1798614723,
 "systolic":118,"diastolic":76,"irregular":false,"pulse":62}
```

`bone` is the bone mass in kg as measured by the scale (Runalyze receives it as percent).

State (`<base>/state`):

```json
{"version":"0.1.0","ip":"192.168.1.57","rssi":-61,"uptime":3600,"heap":54012,"wake":"boot",
 "scale":"scanning","lastContact":1797276470,"queue":0,"uploaded":2,"lastUpload":1797276483,"lastHttp":201}
```

### Connection

- **Without TLS:** persistent connection while Wi-Fi is up, last will `offline` on `<base>/availability`,
  state every 5 minutes.
- **With TLS:** a TLS session needs ~45 KB of heap, which the ESP32-C3 cannot spare next to the BLE
  stack. The device therefore connects only to publish (new measurements, connection test), with the
  BLE stack paused, and disconnects again. Home Assistant entities then have no availability topic.
- Certificates are always verified: either against the built-in bundle of public CAs (e.g. Let's
  Encrypt) or against your own CA certificate (PEM, uploaded in the UI, stored in LittleFS).
  There is no "insecure" option.
- The password is write-only like the Runalyze tokens; it is exported only with "include secrets".
- Unsent measurements are kept in RAM (up to 16) and retried with backoff (15 s … 15 min).

### Home Assistant discovery

With *Home Assistant einrichten* the device publishes retained discovery messages
(`<prefix>/sensor/sb32_<id>/<object>/config`, prefix `homeassistant`):

- per active user: weight, body fat, body water, muscle, bone mass, kcal, time of the last measurement
- per person assigned to the blood pressure monitor: systolic, diastolic, pulse, time of the last reading
- device (diagnostic): Wi-Fi signal, upload buffer, last scale contact, firmware version

All entities belong to one device *ScaleBridge32*. Discovery is sent again after every change of the
MQTT settings, a user's name/state or the firmware version; switching discovery off removes the entities.

## REST API (`/api/v1`)

Create an API key in the UI (shown once; only a salted hash is stored). Send it as
`Authorization: Bearer <key>` or `X-Api-Key: <key>`. The key gives access to these endpoints only,
not to the settings.

| Method | Path | Description |
|---|---|---|
| GET | `/api/v1/status` | version, Wi-Fi, scale, upload, power, MQTT, active users |
| GET | `/api/v1/measurements` | the last measurements of active users (`uploaded`: reached Runalyze): `measurements` = weighings, `bloodPressure` = blood pressure |
| POST | `/api/v1/upload` | retry buffered uploads now |
| POST | `/api/v1/reboot` | restart |

```bash
curl -H "Authorization: Bearer sb32_…" http://scalebridge32.local/api/v1/status
```

API requests do **not** keep Wi-Fi on in Wi-Fi-off mode (a polling client would otherwise keep it on
for ever); with Wi-Fi-off mode the API is only reachable while Wi-Fi happens to be on.

Home Assistant example (`configuration.yaml`):

```yaml
rest:
  - resource: http://scalebridge32.local/api/v1/measurements
    headers:
      Authorization: !secret scalebridge32_api_key   # "Bearer sb32_…"
    scan_interval: 300
    sensor:
      - name: "Waage letzte Messung Gewicht"
        value_template: "{{ value_json.measurements[0].weight if value_json.measurements else none }}"
        unit_of_measurement: "kg"
```
