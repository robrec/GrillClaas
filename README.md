# GrillClaas

Die [GrillEye Pro+](https://www.grilleye.com/end-of-line/) ist ein Grillthermometer mit acht
Fühlern. Anfang 2025 hat der Hersteller die Cloud abgeschaltet, seitdem funktioniert das Gerät
nur noch über Bluetooth mit etwa 10 m Reichweite. Die zugehörige App ist inzwischen aus dem
App Store verschwunden.

GrillClaas ersetzt die Cloud im eigenen Netz: Das Thermometer verbindet sich wie früher,
die Messwerte landen auf einer eigenen Weboberfläche, und Alarme kommen aufs Handy.
**Das Gerät muss dafür nicht geöffnet und die Firmware nicht verändert werden.**

![Weboberfläche](docs/screenshot.png)

## Wie das geht

Die GrillEye verbindet sich beim Einschalten mit `api.grilleye.com` auf Port 443 und baut dort
eine WebSocket-Verbindung auf. Drei Dinge machen den Ersatz einfach:

1. Der Hostname lässt sich im eigenen Netz umbiegen.
2. **Das Gerät prüft das Server-Zertifikat nicht**, ein selbstsigniertes genügt.
3. Über die Verbindung läuft dasselbe Protokoll wie über Bluetooth, nur mit einem anderen
   Transport. Es ist in [docs/protocol.md](docs/protocol.md) vollständig beschrieben.

## Zwei Varianten

| | [`firmware/`](firmware/) – ESP32-S3 | [`server/`](server/) – Docker |
|---|---|---|
| Hardware | ein ESP32-S3 (ca. 10 €) | ein Rechner, der durchläuft |
| DNS | eigenes WLAN für die GrillEye, **keine Router-Einstellung nötig** | Hostname im Router umbiegen |
| Einrichtung der GrillEye | per Knopf in der Weboberfläche | mit den Python-Werkzeugen |
| Verlauf | im PSRAM, bis 24 h | SQLite, unbegrenzt |
| Notbetrieb | liest per Bluetooth weiter, wenn das WLAN ausfällt | – |

Beide bieten dieselbe Weboberfläche und dieselbe REST-API.

## Funktionen

- Live-Werte aller acht Fühler, Akku, Signal, Verbindungsstatus
- je Fühler: Name, Display-Text am Gerät, Zieltemperatur, Mindestwert für einen Bereich,
  Timer, Alarm quittieren
- Geräte-Einstellungen: °C/°F am Display, Summer stumm, Alarm bei Verbindungsabbruch, Abkühlzeit
- Verlauf mit Zeitraumwahl, Fadenkreuz und Tabellenansicht, hell und dunkel
- Benachrichtigungen per [ntfy](https://ntfy.sh): die Alarme der GrillEye selbst und eigene
  Warnungen (bald fertig, Fühler abgesteckt, Akku schwach, Gerät offline)
- Rohdaten-Protokoll für eigene Untersuchungen

## Schnellstart

### ESP32-S3

```sh
cd firmware
./tools/build.sh build          # baut im ESP-IDF-Container, nichts lokal zu installieren
./tools/build.sh -p /dev/ttyACM0 flash monitor
```

Danach mit dem WLAN `GrillClaas` verbinden (Passwort `grillclaas`), im Browser
`http://192.168.5.1` öffnen, unter „GrillClaas“ das Heimnetz eintragen und auf
„GrillEye koppeln“ drücken. Mehr in [firmware/README.md](firmware/README.md).

### Docker

```sh
cd server
docker compose up -d --build
```

Dann im Router `api.grilleye.com` auf diesen Rechner zeigen lassen und die Weboberfläche
unter Port 8088 öffnen. Mehr in [server/README.md](server/README.md).

## Ordner

| Ordner | Inhalt |
|---|---|
| [`docs/`](docs/) | Protokoll, Vorgehen beim Zurückentwickeln, der ursprüngliche Report |
| [`firmware/`](firmware/) | ESP-IDF-Projekt für den ESP32-S3 |
| [`server/`](server/) | Python-Server im Docker-Container |
| [`tools/`](tools/) | Python-Werkzeuge für Bluetooth und zum Untersuchen |

## Rechtliches und Haftung

GrillClaas ist ein unabhängiges Projekt und steht in keiner Verbindung zu G&C oder GrillEye.
Alle Marken gehören ihren Eigentümern. Das Protokoll wurde durch Beobachtung des eigenen Geräts
und Analyse der frei angebotenen App ermittelt, um ein gekauftes Gerät weiter nutzen zu können.

**Ein Thermometer-Alarm ersetzt keine Aufsicht am Grill.** Die Zustellung von Nachrichten über
Funk und Push ist nicht garantiert. Benutzung auf eigene Gefahr.

## Lizenz

[MIT](LICENSE)
