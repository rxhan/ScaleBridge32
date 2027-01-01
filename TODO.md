# ScaleBridge32 – TODO

Status: `[ ]` offen · `[~]` in Arbeit · `[x]` erledigt · `[T]` wartet auf Test durch Johannes

## Phase 0 – Entwicklungsumgebung
- [x] Bestandsaufnahme (Debian 13, Python 3.13, Git 2.47 vorhanden; pipx/pio/gh/udev/dialout fehlen)
- [x] `scripts/setup-dev.sh`, `scripts/setup-dev.ps1`
- [x] `docs/development-setup.md` (inkl. Begründung pioarduino)
- [x] Setup-Skript ausgeführt (apt, gh, udev ok; PlatformIO 6.2.0 per pipx; Skript gegen root-Lauf gehärtet)
- [x] Gruppe `dialout` (manuell gesetzt)
- [x] Smoke-Build esp32 / esp32c3 / esp32s3 (pioarduino 61.04.00, Arduino-ESP32 4.0.0 / IDF 6.1.1)
- [ ] `pio device list` mit allen drei Boards, Chip-Typen per esptool ermitteln (**verschoben: Boards noch nicht vorhanden**, spätestens vor Phase 3 nachholen)

## Phase 1 – Projektgerüst
- [x] Git-Repo + `.gitignore` (vorgezogen für Phase-0-Commit)
- [x] `.editorconfig`, `.clang-format`, `secrets.example.h`, `CHANGELOG.md`
- [x] `platformio.ini` mit esp32 / esp32c3 / esp32s3 / native, gepinnt auf pioarduino 55.03.313 (Arduino 3.3.13)
- [x] Partitionstabelle 4 MB: 2× OTA (1,875 MB) + LittleFS 128 KB + Coredump
- [ ] Optional: Partitionstabellen für 8/16 MB, sobald die Boards bekannt sind
- [x] Modulstruktur ble/ scale/ runalyze/ web/ config/ storage/ net/ system/
- [x] Logging mit Loglevel + Ringpuffer, Version aus `VERSION` + git describe einkompiliert
- [x] Statischer RAM-Bedarf je Chip (`docs/heap.md`); Laufzeit-Heap braucht Hardware

## Phase 2 – Protokoll
- [x] `docs/protocol-bs44x.md` mit Quellen (BS440 @349287e, openScale @3b044f2); Lizenz: eigene Implementierung, kein Code übernommen → MIT möglich
- [x] Parser (Person, Gewicht, Körperdaten), Zeit-Sync-Kommando, Epochen-Erkennung (disjunkte Plausibilitätsfenster)
- [x] Session: Duplikate, Zusammenführen Gewicht+Körper, Filter „zuletzt hochgeladen“ + Backfill-Grenze, Plausibilität
- [x] Runalyze-JSON (Feldnamen aus lildude/runalyze bestätigt, offizielle Doku-URL liefert 404)
- [x] Unit-Tests `pio test -e native`: 21/21 grün
- [ ] `build-essential` lokal installieren (Johannes), damit `pio test -e native` ohne Hilfskonstrukt läuft

## Phase 3 – BLE  `[T]`
- [x] NimBLE-Scan (passiv mit MAC, aktiv ohne MAC/bei UI-Suche), Auto-Übernahme der ersten BS44x
- [x] Verbinden, Indications (Gewicht, Körper, Person), Zeit-Sync, Session-Ende per Idle/Disconnect/Limit
- [x] Zusammenführen pro Person/Zeitstempel, Duplikat-Schutz (lastQueued je Person in NVS), Backfill 7 Tage
- [x] Minimal-WLAN + NTP vorgezogen (Zeit-Sync braucht die Uhrzeit)
- [ ] **Test an echter BS444 (Johannes, sobald Boards da sind)**
- [ ] Timeouts (Idle 5 s, keine Daten 20 s, Limit 90 s, Cooldown 60 s) an echter Waage justieren

## Phase 4 – WLAN, NTP, Runalyze  `[T]`
- [x] WLAN, NTP, Zeitzone (POSIX-TZ, Standard Europe/Berlin)
- [x] Runalyze-Upload (TLS mit x509-Bundle), Feldnamen verifiziert (`docs/runalyze-api.md`)
- [x] Offline-Ringpuffer (LittleFS, 100 Einträge) mit Retry/Backoff (30 s … 1 h)
- [x] Token-Healthcheck (GET), Testmessung, ungültiger Token blockiert nur die eigene Person
- [x] BLE-Scan während TLS pausiert
- [x] IRAM-Überlauf ESP32 classic gelöst (kein strftime; Reserve beobachten, notfalls custom_sdkconfig ohne PSRAM)
- [ ] **Echter Upload-Test (Johannes, mit Token in secrets.h oder ab Phase 5 per Web-UI)**

## Phase 5 – Web-Oberfläche
- [x] Setup-AP `ScaleBridge32-XXXX` + Captive Portal (DNS + Probe-URLs), Fallback-AP nach 3 min ohne WLAN
- [x] mDNS `scalebridge32.local`, Admin-Passwort (SHA-256 + Salt), Sessions (Cookie, HttpOnly, SameSite=Strict), Login-Sperre, CSRF-Header
- [x] Seiten Status / WLAN / Waage / Runalyze / System / Log (SSE), Export/Import, Werksreset
- [x] i18n-fähige Strings (`web/i18n.js`, DE), Dark Mode, responsive
- [x] Web-Assets gzip in Firmware eingebettet (12,7 KB)
- [ ] **Browser-Test auf echter Hardware (Johannes)**

## Phase 6 – OTA
- [x] Web-Upload (`/api/ota`) mit Prüfung: Magic 0xE9, Chip-ID, App-Descriptor (lehnt Factory-/Bootloader-Images ab), Größe; Fortschrittsbalken
- [x] Auth im Upload-Handler selbst (Upload-Chunks kommen vor der Middleware), Abbruch nach 30 s Stillstand
- [x] Rollback: `verifyRollbackLater()` → Image bleibt PENDING_VERIFY, Bestätigung nach 60 s Laufzeit + Netzwerk (spätestens 5 min); Absturz vorher → Bootloader-Rollback; Anzeige in der UI
- [x] ArduinoOTA nur in `*-ota`-Environments (Passwort aus secrets.h / `SB32_OTA_PASSWORD`)
- [ ] **OTA- und Rollback-Test auf Hardware (Johannes)**
- [ ] Optional später: Update-Check gegen GitHub Releases

## Phase 7 – Feinschliff
- [x] Code-Durchsicht: Captive-Portal-Umleitung nur für AP-Clients (Bugfix), Heartbeat alle 10 min
- [x] Rollback-Testschalter `SB32_TEST_ROLLBACK`, Testplan + Langzeittest in `docs/testing.md`
- [x] Statische Speicher-/Flash-Werte je Chip in `docs/heap.md`
- [ ] **Laufzeit-Heap auf allen drei Chips messen (braucht Boards)**
- [x] Langzeittest (Johannes): erfolgreich, bestätigt am 2026-12-17

## Phase 8 – Doku & GitHub
- [x] README (EN) mit Screenshots (UI-Mock `scripts/ui_mock.js`), docs/de/anleitung.md, architecture.md (Mermaid), CHANGELOG.md
- [x] CONTRIBUTING.md, Issue-Templates (Bug / neue Waage), .editorconfig, .clang-format
- [x] GitHub Actions: ci.yml (native Tests + 3 Targets), release.yml (Tag `v*` = VERSION → Release mit App- und Factory-.bin je Chip, SHA256SUMS, Pages)
- [x] Web-Installer (ESP Web Tools 10.5.2, `site/` + `scripts/make_installer_site.py`, lokal mit echten Factory-Images getestet)
- [x] Secret-/MAC-/WLAN-Check von Arbeitsbaum und Historie
- [x] Repo-Sicherheit (2026-12-17): Rulesets main (kein Force-Push/Löschen) und Tags `v*` (unveränderlich), unveränderliche Releases, Dependabot-Warnungen + Security-Updates + `dependabot.yml` (Actions), private Sicherheitsmeldungen + SECURITY.md, nur GitHub-Actions erlaubt, Wiki aus
- [x] LICENSE MIT (bestätigt)
- [x] Repo `rxhan/ScaleBridge32` öffentlich, Beschreibung, Topics, Pages-Quelle „GitHub Actions“, erster Push
- [x] CI auf GitHub grün (Unit-Tests + esp32/esp32c3/esp32s3)
- [x] Hardwaretest ESP32-C3 (2026-12-14, ohne Waage): Boot, WLAN, NTP, mDNS, Login/API, OTA (inkl. Ablehnung falscher Images, Rollback), HTTPS-Token-Check gegen runalyze.com, BLE-Suche, Heap
- [x] Runalyze mit echtem Token (Health Weight Read+Write): Token-Check 200, Testmessung 201, kam in Runalyze an
- [x] Hardwaretest mit Waage (2026-12-14, BS444 Name `013197…`): BLE-Session 11,6 s, 29 Gewicht/29 Körper-Frames, Epoche 2010 erkannt, Upload 201
- [ ] Nach Fix BLE-Stack im Cooldown: Heap-Minimum beim Upload direkt nach dem Wiegen prüfen (vorher 148 B)
- [ ] Heap-Minimum 4,8 KB während Suche + offener Weboberfläche untersuchen
- [x] WLAN-Seite auf dem C3 getestet (2026-12-17): Validierung, eigene NTP-/DNS-Server bei DHCP, feste IP, Rückfall auf DHCP nach 180 s bei falscher Adresse
- [x] Tag `v0.1.0` (2026-12-17) → Release + Web-Installer
- [x] Update von GitHub-Releases: tägliche Prüfung, Installation per Knopf, optionales Auto-Update (nachts), `ota.json` im Release-Workflow, Prüfung Chip/Größe/SHA-256, fehlgeschlagene Version gesperrt
- [x] Systemdetails auf der System-Seite (Hardware, Software, Speicher, Netzwerk)
- [x] Update gesperrt, solange die laufende Firmware unbestätigt ist (Hardware getestet)
- [x] GitHub-Update End-to-End auf dem C3 (2026-12-14): lokaler Server (falsche SHA abgelehnt, Installation), temporäres Pre-Release über HTTPS (Redirect, CA-Bundle, 20 s), Rollback-Erkennung mit absichtlich abstürzender Version
- [ ] Optional später: 8/16-MB-Partitionstabellen

## Phase 9 – Energie, MQTT, API
- [x] Wochenplan 7 × 96 Slots (NVS), Tiefschlaf in Ruhe-Slots, Aufwachen per Timer (nächster Wach-Slot, mind. täglich) und Weck-Pin; Halte-Gründe (Startphase, Web, Waage, Upload, Update, …)
- [x] WLAN nur bei Bedarf: `net::require()`, 5 min nach Kaltstart und nach Web-Nutzung, NTP alle 12 h, Uhrzeit über Tiefschlaf gültig
- [x] Status-LED (aus / an / 60 s blinken), einfache LED oder WS2812 (nicht klassischer ESP32: IRAM)
- [x] MQTT (PubSubClient): ohne TLS dauerhaft (LWT), mit TLS kurz; eigenes CA-Zertifikat; Passwort write-only; HA-Discovery
- [x] REST-API `/api/v1` mit API-Schlüssel (nur Hash gespeichert, einmal angezeigt)
- [x] UI: Seiten Energie (Matrix mit Malen, Vorlagen) und MQTT & API; Export/Import; Mock
- [x] Hardwaretest C3 (2026-12-14): MQTT ohne TLS (falsches/richtiges Passwort, Discovery, LWT), mit TLS (eigene CA ok, öffentliche CA lehnt selbst signiert ab, 3 Wechselrunden), REST-API (Schlüssel, 401-Fälle, Widerruf), Ruhezeit 21:30–22:00 (Schlaf nach Web-Nachlauf, Timer-Wecken, Uhr gültig)
- [ ] Untersuchen (C3, 2026-12-15): nach Software-Neustart scheitert die erste WLAN-Anmeldung (Grund 209/34, dann 36), Verbindung erst nach ~20 s
- [x] Min. freier Heap < 1 KB: Ursache paralleles Laden der Weboberfläche (6 Dateien) → eine gebündelte Seite (7cb9125)
- [x] TLS-Reserve: mbedTLS-Sendepuffer 4 KB (custom_sdkconfig); 10/10 MQTT-TLS-Tests unter Last, GitHub- und Runalyze-TLS ok (2026-12-15). Preis: Chip-Wechsel beim Bauen 7–9 min
- [x] CI-Laufzeit mit custom_sdkconfig: Cache greift, ~2 min pro Chip (Lauf für d6479fb)
- [ ] Hardwaretest mit Nutzer: WLAN-Aus + Wiegen (WLAN kommt für Upload/MQTT zurück), LED-Blinken, Weck-Pin (GPIO 4 → GND)
- [ ] Stromaufnahme messen (wach / WLAN aus / Tiefschlaf)

## Phase 10 – Blutdruckmessgerät BW 360 connect  `[T]`
- [x] Protokoll recherchiert (`docs/protocol-bw360.md`): Standarddienst 0x1810/0x2A35, Uhr 0x2A2B, 2 Benutzer
- [x] Parser, Zeitkorrektur, Sitzung, Runalyze-JSON mit Unit-Tests (echte Mitschnitte aus fremdem Projekt)
- [x] BLE-Client für zwei Geräte, Upload, MQTT/HA, REST-API, Weboberfläche (Seite „Geräte“), Export/Import
- [x] Fehler behoben: BLE blieb aus, solange alle Puffer-Einträge auf einen neuen Token warteten
- [x] Test mit echtem BW 360 (2026-12-31): Koppeln, drei Messungen kurz nacheinander, Benutzer 1, Zeiten richtig
- [ ] Noch ungetestet: Benutzer 2, Korrektur einer falsch gehenden Uhr, Nachholen nach einer Ruhezeit
- [x] Runalyze-Upload mit echtem Token: Recht „Health Blood Pressure: Write“ (ohne: 403, Messungen bleiben im Puffer)
- [x] Heap auf dem C3 seit dem Start mit BW-360-Sitzungen und Uploads: Minimum 28,9 KB
- [x] Release 0.2.0 (2026-12-31)

## Phase 11 – Automatische Updates mit Ruhezeiten (0.2.1)
- [x] Gefundene Version im RTC-Speicher, Weckruf um 02:01 nur bei wartendem Update, Grenzen pro Nacht
- [x] Tägliche Suche auch bei kurzer Wachzeit; Hinweis und Repo-Link auf der Seite System
- [x] Nachttest auf dem C3 (2027-01-01): Testversion 0.1.9 hat in der Ruhezeit selbst 0.2.0 installiert und bestätigt
- [x] Absturzbericht auf der Seite System: Zeitpunkt, Version, Task, Download; ELF-Dateien im Release
- [x] Absturzbericht auf dem C3 geprüft (2027-01-01, `SB32_TEST_CRASH`): Zeitpunkt auf 1 s genau, Download vollständig
- [x] Release 0.2.1 (2027-01-01)
