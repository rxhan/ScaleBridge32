// Copy to include/secrets.h for development builds (git-ignored).
// Values here are only used as defaults when NVS holds no configuration.
// NEVER commit include/secrets.h.
#pragma once

#define SB32_DEV_WIFI_SSID ""
#define SB32_DEV_WIFI_PASS ""
#define SB32_DEV_SCALE_MAC ""            // e.g. "aa:bb:cc:dd:ee:ff"
#define SB32_DEV_ADMIN_PASSWORD ""
// Runalyze personal API token for scale user 1 (optional)
#define SB32_DEV_RUNALYZE_TOKEN_P1 ""
// Password for ArduinoOTA (only in the *-ota development environments)
#define SB32_DEV_OTA_PASSWORD ""
