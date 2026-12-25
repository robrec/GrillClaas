# GrillClaas auf dem ESP32-S3

Ersetzt die GrillEye-Cloud auf einem Mikrocontroller. Kein Rechner muss durchlaufen,
und am Router ist nichts einzustellen.

## Warum ohne Router-Einstellung

Der ESP spannt ein eigenes kleines WLAN namens `GrillClaas` auf und ist dort selbst
DNS-Server. Darin löst **jeder** Name auf den ESP auf, also auch der Hostname der alten Cloud.
Gleichzeitig hängt er als normaler Client im Heimnetz, dort erreichst du die Weboberfläche.

```
GrillEye ──WLAN "GrillClaas"──► ESP32-S3 ──Heimnetz──► Handy, Tablet, ntfy
                                 (DNS + TLS-Server)
```

## Hardware

Entwickelt für ein **ESP32-S3 mit PSRAM**, zum Beispiel ESP32-S3-DevKitC-1 N16R8.
Auf einem klassischen ESP32 läuft es auch, dann ist der Verlauf kürzer (ca. 1 Stunde statt 24)
und der Bluetooth-Notbetrieb sollte abgeschaltet bleiben.

## Bauen und flashen

Nichts muss lokal installiert sein außer Docker. Das Skript holt sich ESP-IDF im Container:

```sh
./tools/build.sh build
./tools/build.sh -p /dev/ttyACM0 flash monitor
```

Beim ersten Lauf erzeugt [`tools/prepare.sh`](tools/prepare.sh) ein selbstsigniertes Zertifikat
in `main/certs/` und packt die Weboberfläche. Beides ist nicht im Repository: Das Zertifikat
gehört zu deinem Gerät allein.

Wer ESP-IDF lokal installiert hat, kann auch direkt `idf.py build` benutzen,
muss aber vorher einmal `./tools/prepare.sh` ausführen.

## Einrichten

1. Nach dem Flashen mit dem WLAN **`GrillClaas`** verbinden, Passwort `grillclaas`.
2. `http://192.168.5.1` im Browser öffnen.
3. Unter **GrillClaas** eintragen:
   - Heimnetz-WLAN und Passwort (damit ist der ESP auch von Handy und Tablet erreichbar)
   - ein eigenes Passwort für das WLAN `GrillClaas`
   - bei Bedarf ein Passwort für die Weboberfläche
   - Speichern, dann **Neu starten**
4. Danach ist die Oberfläche im Heimnetz unter `http://grillclaas.local` erreichbar.
5. GrillEye einschalten und auf **„GrillEye koppeln“** drücken. Der ESP sucht sie per Bluetooth,
   gibt ihr den Zugang zum WLAN `GrillClaas` und setzt sich selbst als Besitzer.
6. GrillEye einmal aus- und wieder einschalten. Sie sollte als verbunden erscheinen.

## Bluetooth-Notbetrieb

Meldet sich die GrillEye länger als 60 Sekunden nicht über WLAN, holt der ESP die Temperaturen
per Bluetooth (Reichweite etwa 10 m). Das lässt sich in den Einstellungen abschalten.
Solange der ESP per Bluetooth verbunden ist, kann sich nichts anderes verbinden.

## Aufbau

| Datei | Inhalt |
|---|---|
| `main/gc_protocol.c` | Nachrichten bauen und erkennen (siehe [docs/protocol.md](../docs/protocol.md)) |
| `main/gc_device.c` | HTTPS-Server auf 443, WebSocket für die GrillEye |
| `main/gc_api.c` | Weboberfläche und REST-API auf Port 80 |
| `main/gc_net.c` | WLAN (AP + Client), DNS-Server, mDNS, Zeit über NTP |
| `main/gc_ble.c` | Bluetooth: koppeln und Notbetrieb |
| `main/gc_state.c` | Messwerte, Verlauf im PSRAM, Alarmregeln, ntfy |
| `main/gc_config.c` | Einstellungen als JSON im NVS |
| `main/web/index.html` | die Weboberfläche, gepackt ins Flash gelegt |

## Tests

Die Protokoll-Schicht lässt sich ohne Hardware prüfen:

```sh
sh test/run.sh
```

Die erwarteten Bytes stammen aus Mitschnitten am echten Gerät.
