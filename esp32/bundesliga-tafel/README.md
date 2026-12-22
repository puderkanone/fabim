# Bundesliga-Tafel für das ESP32 „Cheap Yellow Display“

Ein kleines Touch-Display für den Schreibtisch, passend zur Website <https://puderkanone.github.io/fabim/>:

- **Spieltag**: alle Spiele mit Anstoßzeit, Live-Stand (grün) und Endstand
- **Tabelle**: zwei Seiten zu je 9 Vereinen, farbige Zonen (Champions League, Europapokal, Relegation, Abstieg)
- **Mein Verein**: Platz, Punkte, aktuelles oder nächstes Spiel mit Countdown
- **Tor-Alarm**: großer Hinweis auf dem Display, RGB-LED in Vereinsfarbe, Torjubel aus dem Lautsprecher
- **Konferenz** (alle Spiele von heute) und **Live-Aufstellungen** auf dem Spielfeld
- Daten von **OpenLigaDB** (Spielplan, Tabelle) und **ESPN** (Live-Stände, Aufstellungen), beide ohne Konto, verschlüsselt über HTTPS mit Zertifikatsprüfung
- WLAN, Liga und Verein stellst du **am Handy** ein, ohne Programmieren und ohne Passwort im Code

> Stand: Der Code wird bei jeder Änderung automatisch auf GitHub kompiliert (Workflow „ESP32-Tafel bauen“). Diese Version ist auf echter Hardware noch **nicht getestet**.

## Am einfachsten: mit einem Klick im Browser installieren

Seite **<https://puderkanone.github.io/fabim/esp32/>** in Chrome oder Edge am PC öffnen, Display per USB anstecken, Variante wählen, „Installieren“. Ganz ohne VS Code oder PlatformIO.

## Was du brauchst

| Teil | Hinweis |
|---|---|
| ESP32-2432S028R („Cheap Yellow Display“, 2,8 Zoll) | Pflicht |
| USB-Datenkabel (Micro-USB oder USB-C, je nach Board) | kein reines Ladekabel |
| USB-Netzteil 5 V, mind. 1 A | z. B. altes Handy-Ladegerät |
| Mini-Lautsprecher 8 Ω, 1–2 W, JST-Stecker 1,25 mm (2-polig) | für den Torjubel, optional |
| Gehäuse/Ständer für 2,8-Zoll-CYD | optional |

Die Einkaufsliste mit Links steht auch in Obsidian unter „2026-12-17 ESP32-Projektideen“.

## Selbst kompilieren und aufspielen (für Bastler, ca. 20 Minuten)

1. **Visual Studio Code** installieren: <https://code.visualstudio.com/>
2. In VS Code links auf „Erweiterungen“ und **PlatformIO IDE** installieren. VS Code danach neu starten.
3. **USB-Treiber**: Die meisten Boards nutzen den Chip **CH340**. Wenn Windows das Board nicht erkennt: Treiber „CH340“ vom Hersteller WCH installieren (<https://www.wch-ic.com/downloads/CH341SER_EXE.html>).
4. In VS Code **Datei → Ordner öffnen** und diesen Ordner `esp32/bundesliga-tafel` wählen.
5. Board per USB anstecken.
6. Unten in der blauen Leiste auf **→ (Upload)** klicken. Beim ersten Mal lädt PlatformIO alles Nötige herunter, das dauert ein paar Minuten.
7. Falls „Failed to connect“ erscheint: beim Hochladen kurz die **BOOT**-Taste auf dem Board gedrückt halten.

**Anzeige sieht komisch aus?** Es gibt drei Varianten des Displays. In VS Code unten links auf `env:cyd` klicken und die nächste wählen:
- `cyd-usbc`, wenn die Farben invertiert aussehen (Schwarz statt Weiß),
- `cyd-st7789`, wenn die Anzeige leer oder verschoben bleibt (USB-C-Boards mit ST7789-Chip).

## Einrichten am Handy

1. Nach dem Aufspielen zeigt die Tafel „Einrichtung“.
2. Am Handy das WLAN **„Bundesliga-Tafel“** wählen. Die Einrichtungsseite öffnet sich von selbst (sonst im Browser `192.168.4.1` aufrufen).
3. „Configure WiFi“ antippen, **dein Heim-WLAN** wählen, Passwort eingeben.
4. Darunter eintragen:
   - **Liga**: `bl1` (1. Bundesliga) oder `bl2` (2. Bundesliga)
   - **Mein Verein**: ein Teil des Namens, z. B. `Dortmund`, `Bayern`, `HSV`
   - **Ton bei Toren**: `1` an, `0` aus
   - **HTTPS ohne Zertifikatsprüfung**: `0` lassen. Nur auf `1`, wenn dauerhaft „HTTPS-Fehler“ oben rechts steht (dann zeigt die Tafel ein „!“).
5. Speichern. Die Tafel verbindet sich und zeigt den Spieltag.

Das WLAN-Passwort liegt nur im Speicher des ESP32, nirgends im Code oder auf GitHub.

**Neu einrichten** (anderes WLAN, anderer Verein): Board vom Strom nehmen, **BOOT-Taste gedrückt halten**, Strom wieder anschließen und 3 Sekunden weiter halten.

## Bedienung

- **Rote Kopfzeile antippen** (Symbol mit drei Strichen): **Menü** mit zwölf Kacheln wie Apps auf dem Handy. Kopfzeile noch einmal antippen = zurück.

  | Kachel | Was sie macht |
  |---|---|
  | **Live** | Spieltag mit Live-Ständen |
  | **Konferenz** | Alle Spiele von heute aus 1. Liga, 2. Liga und Pokal, laufende zuerst |
  | **Tabelle** | Tabelle in zwei Hälften |
  | **Verein** | Dein Verein mit Platz, Spiel und Countdown. Oben rechts „aendern“ öffnet die Vereinsauswahl |
  | **Plan** | Die nächsten fünf Spiele deines Vereins, auch Pokal und Champions League |
  | **Uhr** | Große Uhr mit dem nächsten Spiel |
  | **Liga** | 1. Bundesliga → 2. Bundesliga → DFB-Pokal |
  | **Tore** | Hinweis bei allen Spielen oder nur bei deinem Verein |
  | **Ton** | an / aus |
  | **Licht** | nachts aus (23 bis 7 Uhr fast dunkel und still) → hell → gedimmt |
  | **Wechsel** | automatischer Wechsel der Ansichten an / aus |
  | **Optionen** | Einrichtungsseite, z. B. für ein neues WLAN, ohne etwas zu löschen |
- **Eigener Verein**: Erinnerung 15 Minuten vor Anpfiff, blinkender Rahmen und LED bei Tor und Sieg, Hinweis beim Abpfiff.
- **Nachts**: Das erste Antippen macht nur das Licht an.
- **Ein Spiel antippen** (Spieltag oder Konferenz): Aufstellung, links Heim, rechts Gast. Aufs Spielfeld tippen zeigt das andere Team, die Kopfzeile führt zurück. Grau mit rotem Pfeil = ausgewechselt.
- In den anderen Ansichten: **rechts antippen** = nächste Ansicht, **links antippen** = vorherige.
- **Lange drücken** (gut 1 Sekunde): Gerätetest mit Version, WLAN-Stärke, LED-, Ton- und Touch-Test, Update von Hand.
- Automatischer Wechsel: sonst alle 20 Sekunden reihum. Während Live-Spielen steht öfter und länger (30 s) der Spieltag. Nach Antippen 1 Minute Pause. Im Menü unter „Wechsel“ abschaltbar, dann bleibt die gewählte Ansicht stehen.
- Bei einem Tor: großer Hinweis mit Spiel, Torschütze und Minute (antippen = wegklicken). Danach springt die Tafel auf den Spieltag, und das Spiel bleibt **3 Minuten grün markiert** („TOR 63'“, Torschütze-Mannschaft gelb).
- **Demo ohne WLAN**: beim Einschalten in den ersten Sekunden den Bildschirm antippen.
- **Updates**: Die Tafel spielt neue Versionen selbst über WLAN ein (kurz nach dem Start, dann einmal am Tag, nie während Live-Spielen). Sofort: Gerätetest → „Update“.
- Oben rechts steht „Stand hh:mm“. Ein „!“ davor heißt: Die Zertifikatsprüfung ist in den Einstellungen abgeschaltet.
- „Uhrzeit fehlt“: Die Tafel wartet noch auf die Internetzeit (nötig für die Zertifikatsprüfung). „HTTPS-Fehler“: Verbindung oder Zertifikat stimmt nicht.

## Wie oft wird abgefragt?

- Normal alle 15 Minuten, während Live-Spielen alle 30 Sekunden bei ESPN. Antwortet ESPN nicht, übernimmt OpenLigaDB.
- Spielt dein Verein in einem anderen Wettbewerb als dem angezeigten, wird sein Spiel trotzdem verfolgt (Tor-Alarm).
- Dabei fragt die Tafel zuerst nur „Hat sich am Spieltag etwas geändert?“ (`getlastchangedate`, wenige Bytes) und lädt den Spieltag nur dann neu. Das schont OpenLigaDB.
- Der Spieltag wird gefiltert eingelesen (nur Namen, Tore, Zeiten), damit der kleine Speicher reicht.

## Dateien

- `platformio.ini`: Board, Bibliotheken und Display-Einstellungen (drei Varianten: `cyd`, `cyd-usbc`, `cyd-st7789`)
- `../firmware/`: fertig gebaute Abbilder für den Web-Installer (legt GitHub automatisch an)
- `src/main.cpp`: das Programm
- `src/certs.h`: Stammzertifikate von Let's Encrypt (ISRG Root X1/X2) für die HTTPS-Prüfung

## Mit der Arduino-IDE statt PlatformIO

1. Bibliotheken installieren: **TFT_eSPI** (Bodmer), **XPT2046_Touchscreen** (Paul Stoffregen), **ArduinoJson** (Version 7), **WiFiManager** (tzapu).
2. In der TFT_eSPI-Bibliothek die Datei `User_Setup.h` durch die Werte aus `platformio.ini` ersetzen (alle Zeilen mit `-D…` als `#define …`).
3. Einen Sketch-Ordner `BundesligaTafel` anlegen, `src/main.cpp` als `BundesligaTafel.ino` und `src/certs.h` hineinkopieren.
4. Board „ESP32 Dev Module“, Partition Scheme „Huge APP“ wählen, hochladen.
