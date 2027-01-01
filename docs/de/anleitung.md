# ScaleBridge32 – Benutzeranleitung

ScaleBridge32 überträgt die Messungen deiner Medisana-Körperanalysewaage BS444 automatisch zu
Runalyze. Ein kleines ESP32-Board steht dafür in Bluetooth-Reichweite der Waage und ist mit deinem
WLAN verbunden. Ein Smartphone, die Medisana-App oder eine Cloud brauchst du nicht.

> ScaleBridge32 ist ein privates Projekt und steht in keiner Verbindung zu Medisana oder Runalyze.

## Was du brauchst

- Medisana BS444, BS440, BS410 oder BS430
- ein ESP32-, ESP32-C3- oder ESP32-S3-Board mit mindestens 4 MB Flash und ein USB-Kabel
- ein USB-Netzteil (5 V) für den Dauerbetrieb
- ein Runalyze-Konto
- ein WLAN mit 2,4 GHz (ESP32-Chips können kein 5 GHz)

## 1. Firmware aufspielen

**Am einfachsten im Browser:** Öffne <https://rxhan.github.io/ScaleBridge32/> in Chrome oder Edge am
Computer, verbinde das Board per USB, klicke auf *Installieren* und wähle den seriellen Port aus.

**Alternativ:** Lade aus den GitHub-Releases die Datei `…-factory.bin` für deinen Chip herunter und
spiele sie mit `esptool` an Adresse `0x0` auf (siehe README).

Klappt das Verbinden nicht: Halte die Taste **BOOT** gedrückt, drücke kurz **RESET/EN**, lass BOOT
los und versuche es erneut. Unter Windows brauchen ältere ESP32-Boards eventuell einen
CP210x- oder CH340-Treiber.

## 2. Ersteinrichtung

1. Versorge das Board mit Strom. Nach wenigen Sekunden erscheint das WLAN **ScaleBridge32-XXXX**
   (XXXX = Ende der MAC-Adresse).
2. Verbinde dein Handy mit diesem WLAN. Die Einrichtungsseite öffnet sich automatisch; falls nicht,
   rufe `http://192.168.4.1/` auf.
3. Lege ein **Admin-Passwort** fest (mindestens 8 Zeichen). Ohne dieses Passwort kann niemand
   Einstellungen ändern oder Firmware aufspielen – gut merken!
4. Tippe auf *Netzwerke suchen*, wähle dein WLAN und gib das WLAN-Passwort ein. *Einrichten*.
5. Verbinde dein Handy wieder mit deinem normalen WLAN und öffne **http://scalebridge32.local/**.
   Funktioniert der Name nicht (manche Android-Geräte), schau im Router nach der IP-Adresse
   von *scalebridge32*.

**Seite WLAN** – später jederzeit änderbar:

- **Aktuelle Verbindung:** Netzwerk, Access Point und Kanal, Signal, IP-Adresse, Gateway, DNS,
  MAC-Adresse, Uhrzeit und letzter Zeitabgleich.
- **IP-Adresse:** *automatisch (DHCP)* oder *fest vergeben* (IP-Adresse, Subnetzmaske, Gateway). Bei
  DHCP sind die aktuellen Werte als Vorschlag eingetragen. Die feste Adresse sollte außerhalb des
  DHCP-Bereichs des Routers liegen (oder im Router für das Gerät reserviert sein). Nach dem Speichern
  ist das Gerät unter der neuen Adresse erreichbar. **Sicherheitsnetz:** Kommt mit der festen Adresse
  3 Minuten lang weder ein Zeitabgleich noch ein Zugriff auf die Weboberfläche zustande, nutzt das
  Gerät bis zum nächsten Neustart wieder DHCP; die Seite WLAN zeigt das dann an.
- **DNS-Server 1 und 2:** leer = vom Router. Eingetragene Server gelten bei fester IP und bei DHCP.
- **Zeitserver (NTP):** bis zu drei Server (Name oder IP), ab Werk `pool.ntp.org`,
  `time.cloudflare.com`, `time.google.com`. Gut geeignet ist auch der eigene Router. Die Zeitzone
  stellst du unter *System* ein.

## 3. Waage koppeln

> **Wichtig: Die Waage sendet nur nach einer vollständigen Messung.** Bluetooth schaltet sie erst
> ein, wenn die Messung einem Benutzerprofil der Waage zugeordnet ist und auch Körperfett usw.
> gemessen wurden – also barfuß, mit eingerichtetem Profil, bis alle Werte angezeigt sind. Nur kurz
> draufstellen oder mit Socken wiegen reicht nicht: Dann sendet die Waage nichts und wird auch bei
> der Suche nicht gefunden.
>
> Im Display der Waage siehst du, was passiert: **Bluetooth-Symbol blinkt** = die Waage sucht eine
> Verbindung (jetzt ist sie für ScaleBridge32 sichtbar); **Symbol leuchtet dauerhaft** = sie ist
> verbunden und überträgt.

1. Seite **Geräte**: Wieg dich vollständig (siehe oben). Sobald im Display das Bluetooth-Symbol
   blinkt, tippe auf *Suche starten*.
2. Nach etwa 15 Sekunden erscheint die Waage als *Medisana BS44x*. Tippe auf *Übernehmen* und dann
   auf *Speichern*.

Einfacher geht es oft so: Wenn noch keine Waage gekoppelt ist, übernimmt ScaleBridge32 die erste
BS44x-Waage automatisch, die es nach einem Wiegen sieht.

Ein Klick auf ein gefundenes Gerät klappt Details auf: Adresstyp, Hersteller, angebotene Dienste,
Sendeleistung und die Rohdaten. Bei Geräten mit fester (öffentlicher) Adresse kannst du den Hersteller
über *online nachschlagen* auf maclookup.app prüfen – dabei wird nur der Herstellerteil der Adresse
(die ersten 3 Bytes) übertragen. Handys, Uhren und Tracker senden meist zufällige, wechselnde
Adressen; dort hilft nur der Hersteller aus den Advertising-Daten.

**Zeitstempel-Epoche:** Die Waagen speichern die Uhrzeit unterschiedlich. *Automatisch erkennen*
funktioniert in der Regel. Stimmen Datum und Uhrzeit der Messungen nicht (z. B. Jahr 1985 oder
2056), wähle für BS444/BS410 *ab 01.01.2010* und für BS430/BS440 *Unix-Zeit*.

**Ältere Messungen:** Die Waage speichert die letzten Messungen. Beim allerersten Kontakt übernimmt
ScaleBridge32 Messungen der letzten 7 Tage (einstellbar, 0 = nur neue).

**Wichtig:** Deaktiviere die Bluetooth-Synchronisation in der Medisana-App *VitaDock* oder halte das
Handy fern. Die Waage spricht immer nur mit einem Gerät.

### Blutdruckmessgerät koppeln (Medisana BW 360 connect, optional)

> Mit einem echten Gerät getestet (Benutzer 1). Benutzer 2 ist noch ungetestet.

1. In Runalyze einen Token verwenden, der zusätzlich die Berechtigung **Health Blood Pressure: Write** hat (Kapitel 4).
2. Blutdruck messen. Sobald das Ergebnis angezeigt wird, auf der Seite **Geräte** auf *Suche starten*
   tippen. Das Gerät erscheint als *Blutdruckmessgerät* (Name `AOJ-35C`); *Übernehmen* tippen.
3. Unter *Benutzer 1 / 2 am Gerät ist* die passende Person wählen (oder *ignorieren*), dann *Speichern*.
   **Die Zuordnung vor dem Speichern prüfen:** Das Messgerät überträgt jede Messung nur einmal.
4. Falls es danach nicht mehr sendet, einfach noch einmal messen. Beim ersten Mal kann die Übertragung
   einige Minuten dauern, weil das Gerät seinen ganzen Speicher sendet (etwa eine Messung pro Sekunde).
   Übernommen werden nur die letzten 7 Tage (Einstellung wie bei der Waage).

Die Uhr des Messgeräts wird bei jedem Kontakt geprüft und bei Bedarf gestellt; ging sie falsch, werden die
Zeiten der übertragenen Messungen korrigiert. Schalte auch hier die Synchronisation mit *VitaDock+* ab,
sonst holt das Handy die Messungen ab.

**Übertragen wird nur, wenn Messgerät und ScaleBridge32 gleichzeitig aktiv sind.** Das Messgerät funkt nur
kurz nach einer Messung. Wenn du Ruhezeiten nutzt (Kapitel 6), lege die Wachzeiten so, dass du darin auch
den Blutdruck misst.

## 4. Runalyze verbinden

1. In Runalyze: *Einstellungen → Personal API* (bzw. *Settings → Personal API*) einen neuen Token
   erzeugen. Als Berechtigung genügt **Health Weight** mit **Read** und **Write**:
   *Write* braucht der Upload, *Read* nur der Knopf *Token testen*. Für ein Blutdruckmessgerät
   zusätzlich **Health Blood Pressure** mit **Write**. Alle anderen Rechte weglassen.
   Tokens haben ein Ablaufdatum – merke es dir.
2. In ScaleBridge32, Seite **Runalyze**: Bei der Person mit deiner Benutzernummer auf der Waage
   (1–8, so wie du sie an der Waage eingerichtet hast) den Token einfügen, *aktiv* anhaken, Namen
   vergeben, *Speichern*.
3. *Token testen* zeigt nach einigen Sekunden „Token gültig“.
4. Optional *Testmessung senden*: Dabei landet ein **echter** Eintrag (nur Gewicht, Zeitpunkt jetzt)
   in Runalyze. Lösche ihn danach dort wieder.

Personen ohne Token oder ohne Haken bei *aktiv* werden ignoriert – ihre Messungen verlassen das Gerät nicht.

Der Token wird nach dem Speichern nie wieder angezeigt. Zum Ändern einfach einen neuen einfügen;
*Token löschen* entfernt ihn.

## 5. Im Alltag

Einfach wiegen. Ein paar Sekunden nach der Anzeige auf der Waage holt ScaleBridge32 die Messung ab;
kurz danach ist sie in Runalyze. Übertragen werden Gewicht, Körperfett, Körperwasser, Muskelanteil
und Knochenanteil (die Waage misst die Knochenmasse in kg; ScaleBridge32 rechnet sie in Prozent des
Körpergewichts um, weil Runalyze einen Prozentwert erwartet). Übertragen wird nur eine vollständige
Messung mit Benutzerprofil (barfuß, mit Körperfett); eine reine Gewichtsmessung, z. B. mit Socken,
sendet die Waage nicht. Das Bluetooth-Symbol im Display blinkt, solange die Waage eine Verbindung
sucht, und leuchtet dauerhaft, während sie überträgt.

Ist das Internet einmal weg, speichert ScaleBridge32 bis zu 100 Messungen und sendet sie später nach –
auch nach einem Stromausfall.

Die Seite **Status** zeigt WLAN, Waage, Upload und die letzten Messungen:

- *im Puffer* – wartet auf den Upload
- *hochgeladen* – in Runalyze angekommen
- *abgelehnt* – Runalyze hat die Messung zurückgewiesen (Details im Log)
- *ignoriert* – Person ohne Token oder inaktiv

## 6. Energie (optional)

Alles auf dieser Seite ist optional; ab Werk ist das Gerät immer wach und das WLAN immer an.

- **Ruhezeiten:** Im Wochenplan legst du auf 15 Minuten genau fest, wann das Gerät arbeitet (grün)
  und wann es im Tiefschlaf ist (grau). Am einfachsten über die Zeile darunter: Tage wählen, *von*/*bis*
  eintragen, *wach* oder *Ruhe* wählen, *Übernehmen* (z. B. Mo–So 23:00–06:00 Ruhe; „bis“ vor „von“
  geht über Mitternacht). Alternativ im Plan waagerecht ziehen; ein Klick auf den Wochentag schaltet
  den ganzen Tag um. Unter dem Plan stehen die Wachzeiten noch einmal als Text.
  Vorlagen: *Immer wach*, *Nachts Ruhe*, *Nur per Kontakt*.
  Solange die Weboberfläche in einem Browser offen ist, bleibt das Gerät wach.
  Im Tiefschlaf ist das Gerät nicht erreichbar. Messungen gehen nicht verloren: Die Waage speichert
  sie und ScaleBridge32 holt sie beim nächsten Kontakt nach. In Ruhezeiten wacht das Gerät alle
  *N* Stunden (einstellbar 1–24, Standard 6) für 90 s auf: Uhrzeit, Upload-Puffer – und du kannst in
  dieser Zeit die Weboberfläche öffnen, die es dann wach hält. Sonst ist es in Ruhezeiten nur über den
  Weck-Kontakt oder eine kurze Stromunterbrechung (danach 5 Minuten wach) erreichbar. Beim Speichern
  von „Nur per Kontakt“ fragt die Seite deshalb nach.
- **WLAN nur bei Bedarf:** WLAN ist dann nur an
  - 5 Minuten nach dem Einschalten,
  - 5 Minuten nach der letzten Nutzung der Weboberfläche (jede Nutzung verlängert),
  - zum Hochladen neuer Messungen, für MQTT, den Zeitabgleich (zweimal täglich) und die Update-Prüfung.

  **Zum Ändern der Einstellungen:** Gerät kurz vom Strom trennen und innerhalb von 5 Minuten die
  Weboberfläche öffnen – solange du sie benutzt, bleibt das WLAN an.
- **Weck-Kontakt:** Ein Schalter an einem GPIO (z. B. in die Waage eingebaut, schließt beim
  Draufstellen) weckt das Gerät aus dem Tiefschlaf. Es sucht sofort nach der Waage, lädt hoch und
  schläft nach der eingestellten Zeit wieder ein. Nur die angebotenen GPIOs können wecken
  (ESP32-C3: GPIO 0–5, empfohlen 3, 4 oder 5; GPIO 2 ist ein Boot-Pin). Kontakt gegen GND mit
  „LOW“ oder gegen 3,3 V mit „HIGH“; bei langen Leitungen zusätzlich 10 kΩ als Pull-up bzw.
  Pull-down. Für „nur per Kontakt“ alle Felder des Wochenplans auf Ruhe setzen.
- **Status-LED:** aus, an, oder 60 Sekunden blinken nach neuen Messungen. Voreingestellt ist die
  blaue LED üblicher Boards (ESP32-C3 SuperMini: GPIO 8, invertiert; ESP32 DevKit: GPIO 2;
  ESP32-S3 DevKitC: RGB-LED an GPIO 48, bei v1.1 GPIO 38). RGB-LEDs werden auf dem klassischen
  ESP32 nicht unterstützt.

## 7. MQTT & API (optional)

- **MQTT:** Broker, Port, optional TLS (mit Zertifikatsprüfung; eigenes CA-Zertifikat möglich),
  Benutzername/Passwort, Basis-Topic. Mit *Home Assistant einrichten* erscheinen Gewicht, Körperfett,
  Wasser, Muskeln, Knochen, kcal und Zeitpunkt der letzten Messung je Person automatisch in Home
  Assistant. *Verbindung testen* sendet einmal den Gerätestatus.
- **REST-API:** *API-Schlüssel erzeugen* – der Schlüssel wird nur einmal angezeigt. Damit können
  Skripte oder Home Assistant Status und Messungen abfragen. Details: [docs/integration.md](../integration.md).

## 8. System

- **Firmware-Update von GitHub:** Das Gerät schaut täglich nach, ob es eine neue Version gibt
  (abschaltbar). Mit **Jetzt prüfen** geht es sofort, mit **Version … installieren** wird sie geladen,
  geprüft (Chip, Größe, SHA-256) und installiert. Mit **automatisch installieren** passiert das nachts
  zwischen 2 und 5 Uhr, wenn keine Messungen mehr auf den Upload warten. Das Gerät braucht dann Strom und
  WLAN. Liegt diese Zeit in einer Ruhezeit, wacht es einmal pro Nacht dafür auf (höchstens etwa 15 Minuten),
  aber nur, wenn eine neue Version vorliegt; klappt es nicht, versucht es das in der nächsten Nacht wieder.
  Die tägliche Suche ist dabei immer eingeschaltet. Startet eine neue Version
  nicht sauber, kehrt das Gerät zur alten zurück und installiert diese Version nicht noch einmal
  automatisch. Nach einem Update ist für etwa eine Minute kein weiteres Update möglich, bis sich die
  neue Firmware bestätigt hat.
- **Firmware-Update aus Datei:** Lade die `.bin`-Datei *ohne* „factory“ im Namen für deinen Chip hoch
  (z. B. `scalebridge32-0.2.0-esp32c3.bin`). Startet die neue Version nicht sauber, kehrt das Gerät
  automatisch zur alten Version zurück.
- **Zeitzone** und **Loglevel** einstellen. Die Netzwerkdetails stehen auf der Seite *WLAN*.
- **Systemdetails:** Chip, Taktfrequenz, Flash, Chiptemperatur, MAC-Adressen, Software-Versionen,
  Laufzeit, Speicher, Dateisystem, WLAN-Verbindung (Kanal, Signal, Gateway, DNS) und Uhrzeit.
- **Absturzbericht:** Ist die Firmware einmal abgestürzt, stehen hier Zeitpunkt, Version und Task des letzten
  Absturzes, und du kannst den Bericht herunterladen. Der Zeitpunkt fehlt, wenn das Gerät danach keine
  Uhrzeit bekam oder der Absturz vor Version 0.2.1 war. Die Datei kann Reste von Passwörtern oder Tokens
  enthalten: nicht öffentlich posten.
- **Konfiguration sichern:** Exportiert alle Einstellungen als Datei. WLAN-Passwort und Tokens nur,
  wenn du den Haken setzt – dann die Datei sicher aufbewahren.
- **Werkseinstellungen:** löscht alles (Eingabe von `RESET` zur Bestätigung).

## Fehlerbehebung

| Problem | Lösung |
|---|---|
| Waage wird nicht gefunden / sendet nicht | Vollständig messen: barfuß, mit Benutzerprofil der Waage, bis auch Körperfett angezeigt wird. Erst dann blinkt im Display das Bluetooth-Symbol und die Waage ist sichtbar. Blinkt es gar nicht, hat die Waage die Messung keinem Profil zugeordnet (Profil auf der Waage einrichten bzw. auswählen). |
| Messung kommt nicht an | Log-Seite öffnen, Loglevel *debug*, erneut wiegen. Erscheint keine Zeile „scale … seen“: MAC auf der Seite Geräte prüfen, VitaDock-App deaktivieren, Board näher an die Waage (unter 5 m). |
| Blutdruckwerte bleiben *im Puffer* | Dem Token fehlt die Berechtigung *Health Blood Pressure: Write* (Hinweis auf der Seite Runalyze). Rechte ändern und *Token testen* drücken, oder neuen Token speichern. Gewicht wird weiter hochgeladen. |
| Blutdruckmessung kommt gar nicht an | Messgerät und ScaleBridge32 müssen gleichzeitig aktiv sein: Ist das Gerät in einer Ruhezeit (Seite Energie), wird nichts übertragen. Während der Wachzeit messen oder das Gerät vorher wecken. |
| Falsches Datum | Epoche auf der Seite Geräte manuell setzen (siehe oben). |
| „Token ohne Schreibrecht“ | Token mit der Berechtigung *Health Weight: Write* neu erzeugen und speichern. |
| „Token gültig, aber ohne Leserecht“ | Kein Problem für den Upload; für *Token testen* zusätzlich *Health Weight: Read* vergeben. |
| „Token ungültig oder abgelaufen“ | In Runalyze einen neuen Token erzeugen und speichern. Gepufferte Messungen werden danach gesendet. |
| Upload-Fehler „network“ | Internet und Uhrzeit (Status-Seite) prüfen. Die Messungen bleiben im Puffer. |
| `scalebridge32.local` geht nicht | IP-Adresse aus dem Router verwenden. |
| Nach Umstellung auf feste IP nicht mehr erreichbar | 3 Minuten warten: Das Gerät fällt bis zum Neustart auf DHCP zurück (IP im Router nachsehen) und zeigt den Hinweis auf der Seite WLAN. Dort die Adresse korrigieren oder auf DHCP zurückstellen. |
| WLAN geändert / Router getauscht | Nach 3 Minuten ohne Verbindung erscheint wieder das WLAN *ScaleBridge32-XXXX*; dort neu einrichten. |
| Admin-Passwort vergessen | Firmware über den Web-Installer neu aufspielen und dabei „Gerät löschen“ wählen. Danach ist alles zurückgesetzt. |

## Datenschutz

Die Messwerte gehen ausschließlich von der Waage und dem Blutdruckmessgerät zum ESP32 und von dort verschlüsselt zu
runalyze.com. Die Weboberfläche ist nur in deinem Heimnetz erreichbar und nutzt dort unverschlüsseltes
HTTP – gib das Gerät nicht ins Internet frei (keine Portweiterleitung).
