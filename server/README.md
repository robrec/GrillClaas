# GrillClaas im Docker-Container

Ersetzt die GrillEye-Cloud auf einem Rechner im Heimnetz. Sinnvoll, wenn dort ohnehin ein
Server läuft und der Router einzelne DNS-Einträge umbiegen kann
(Omada, OPNsense, Pi-hole, AdGuard Home, dnsmasq …).

Wer so etwas nicht hat oder keinen Rechner durchlaufen lassen will, nimmt besser die
[ESP32-Variante](../firmware/): Die braucht keine Router-Einstellung.

## Voraussetzungen

1. **Port 443 frei** auf dem Rechner.
2. **DNS:** `api.grilleye.com` zeigt auf diesen Rechner.
3. **GrillEye im WLAN und mit Besitzer.** Beides erledigt
   [`tools/wifi_provision.py`](../tools/wifi_provision.py) über Bluetooth; ohne gesetzten
   Besitzer baut das Gerät keine Verbindung auf.

## Start

```sh
docker compose up -d --build
```

Weboberfläche: `http://<rechner>:8088`

Beim ersten Start entsteht in `data/tls/` ein selbstsigniertes Zertifikat. Das genügt,
weil die GrillEye Zertifikate nicht prüft.

## Daten

| Pfad | Inhalt |
|---|---|
| `data/config.json` | Einstellungen |
| `data/history.sqlite` | Verlauf, ein Punkt alle 5 Sekunden |
| `data/tls/` | Zertifikat und Schlüssel |

## Einstellungen

In [`docker-compose.yml`](docker-compose.yml):

| Variable | Bedeutung |
|---|---|
| `GRILLCLAAS_PASSWORD` | Passwort für die Weboberfläche (Benutzername beliebig). Ohne das ist sie offen. |
| `TZ` | Zeitzone, wichtig für die Uhr der GrillEye |
| `GRILLCLAAS_UI_PORT` | Port der Weboberfläche, Vorgabe 8088 |

Die Oberfläche gehört ins Heimnetz, nicht ins offene Internet.

## REST-API

Dieselbe wie bei der Firmware.

| Weg | Zweck |
|---|---|
| `GET /api/state` | alles auf einmal: Messwerte, Alarme, Timer, Einstellungen |
| `GET /api/history?minutes=60` | Verlauf |
| `GET /api/log` | Rohnachrichten |
| `POST /api/probe/<0-7>` | `{label, line1, line2, min_c, max_c}` |
| `POST /api/probe/<0-7>/timer` | `{action: start\|stop\|clear, minutes}` |
| `POST /api/probe/<0-7>/ack` | Alarm quittieren |
| `POST /api/settings` | `{fahrenheit, mute, disconnect_alarm, cooldown, push_on_connect}` |
| `POST /api/notify` | ntfy einstellen |
| `POST /api/push` | alle Einstellungen erneut ans Gerät schicken |

Temperaturen gehen in der API immer in **°C** über die Leitung, unabhängig von der Einheit
am Display.
