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

## 3. Waage koppeln

1. Seite **Waage**: Stell dich kurz auf die Waage, damit sie aufwacht, und tippe dann auf
   *Suche starten*.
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

## 4. Runalyze verbinden

1. In Runalyze: *Einstellungen → Personal API* (bzw. *Settings → Personal API*) einen neuen Token
   erzeugen. Als Berechtigung genügt **Health Weight** mit **Read** und **Write**:
   *Write* braucht der Upload, *Read* nur der Knopf *Token testen*. Alle anderen Rechte weglassen.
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
Körpergewichts um, weil Runalyze einen Prozentwert erwartet). Ohne Barfuß-Messung (Socken) liefert
die Waage nur das Gewicht.

Ist das Internet einmal weg, speichert ScaleBridge32 bis zu 100 Messungen und sendet sie später nach –
auch nach einem Stromausfall.

Die Seite **Status** zeigt WLAN, Waage, Upload und die letzten Messungen:

- *im Puffer* – wartet auf den Upload
- *hochgeladen* – in Runalyze angekommen
- *abgelehnt* – Runalyze hat die Messung zurückgewiesen (Details im Log)
- *ignoriert* – Person ohne Token oder inaktiv

## 6. System

- **Firmware-Update von GitHub:** Das Gerät schaut täglich nach, ob es eine neue Version gibt
  (abschaltbar). Mit **Jetzt prüfen** geht es sofort, mit **Version … installieren** wird sie geladen,
  geprüft (Chip, Größe, SHA-256) und installiert. Mit **automatisch installieren** passiert das nachts
  zwischen 2 und 5 Uhr, wenn keine Messungen mehr auf den Upload warten. Startet eine neue Version
  nicht sauber, kehrt das Gerät zur alten zurück und installiert diese Version nicht noch einmal
  automatisch. Nach einem Update ist für etwa eine Minute kein weiteres Update möglich, bis sich die
  neue Firmware bestätigt hat.
- **Firmware-Update aus Datei:** Lade die `.bin`-Datei *ohne* „factory“ im Namen für deinen Chip hoch
  (z. B. `scalebridge32-0.2.0-esp32c3.bin`). Startet die neue Version nicht sauber, kehrt das Gerät
  automatisch zur alten Version zurück.
- **Zeitzone** und **Loglevel** einstellen.
- **Systemdetails:** Chip, Taktfrequenz, Flash, Chiptemperatur, MAC-Adressen, Software-Versionen,
  Laufzeit, Speicher, Dateisystem, WLAN-Verbindung (Kanal, Signal, Gateway, DNS) und Uhrzeit.
- **Konfiguration sichern:** Exportiert alle Einstellungen als Datei. WLAN-Passwort und Tokens nur,
  wenn du den Haken setzt – dann die Datei sicher aufbewahren.
- **Werkseinstellungen:** löscht alles (Eingabe von `RESET` zur Bestätigung).

## Fehlerbehebung

| Problem | Lösung |
|---|---|
| Messung kommt nicht an | Log-Seite öffnen, Loglevel *debug*, erneut wiegen. Erscheint keine Zeile „scale … seen“: MAC auf der Waage-Seite prüfen, VitaDock-App deaktivieren, Board näher an die Waage (unter 5 m). |
| Falsches Datum | Epoche auf der Waage-Seite manuell setzen (siehe oben). |
| „Token ohne Schreibrecht“ | Token mit der Berechtigung *Health Weight: Write* neu erzeugen und speichern. |
| „Token gültig, aber ohne Leserecht“ | Kein Problem für den Upload; für *Token testen* zusätzlich *Health Weight: Read* vergeben. |
| „Token ungültig oder abgelaufen“ | In Runalyze einen neuen Token erzeugen und speichern. Gepufferte Messungen werden danach gesendet. |
| Upload-Fehler „network“ | Internet und Uhrzeit (Status-Seite) prüfen. Die Messungen bleiben im Puffer. |
| `scalebridge32.local` geht nicht | IP-Adresse aus dem Router verwenden. |
| WLAN geändert / Router getauscht | Nach 3 Minuten ohne Verbindung erscheint wieder das WLAN *ScaleBridge32-XXXX*; dort neu einrichten. |
| Admin-Passwort vergessen | Firmware über den Web-Installer neu aufspielen und dabei „Gerät löschen“ wählen. Danach ist alles zurückgesetzt. |

## Datenschutz

Die Messwerte gehen ausschließlich von der Waage zum ESP32 und von dort verschlüsselt zu
runalyze.com. Die Weboberfläche ist nur in deinem Heimnetz erreichbar und nutzt dort unverschlüsseltes
HTTP – gib das Gerät nicht ins Internet frei (keine Portweiterleitung).
