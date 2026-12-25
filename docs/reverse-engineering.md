# Wie das Protokoll gefunden wurde

Für Leute, die etwas Ähnliches mit einem anderen verwaisten Gerät vorhaben. Das Gerät wurde
dabei nie geöffnet und seine Firmware nie verändert. Alle Schritte brauchten nur einen
Linux-Rechner mit Bluetooth.

Der ursprüngliche Analyse-Report, der den Weg vorgezeichnet hat, liegt als
[PDF](GrillEye-Pro-Plus-Reverse-Engineering-Report.pdf) daneben. Er ging noch davon aus, dass
man die Platine öffnen und vielleicht das Zertifikat im Flash tauschen muss. Beides war nicht nötig.

## 1. Bluetooth ansehen

Mit [`tools/gatt_dump.py`](../tools/gatt_dump.py) alle Dienste und Characteristics auslesen und
die Notifications mitschreiben. Dabei kam sofort heraus:

- Das Gerät heißt `GrillEye2` und braucht keine Kopplung.
- Auf `FFF4` kommen jede Sekunde 20 Byte, sobald man die Notifications abonniert.
- Darin stehen 8 × int16 little endian. `0xFFCE` = -50 bedeutet „kein Fühler“.
- Die Firmware stammt erkennbar aus TIs Beispielcode für den CC2541.

Die Einheit war mit einem Blick aufs Display geprüft: ganze °C, keine Zehntel.

## 2. Nicht von einem anderen Modell ausgehen

Für die GrillEye **Classic** gibt es eine [fertige Analyse](https://github.com/ComictypX/ha-grilleye-classic).
Deren Befehle auf `FFF5` wurden hier getestet und bewirkten nichts: Bei der Pro+ ist `FFF5`
der Timer. Ein Befehl zum Umschalten auf °F lief ins Leere, das Display blieb bei °C.

Lehre: Gleiche UUIDs bei verwandten Geräten heißen nicht gleiche Bedeutung.

## 3. Die App lesen

Der Hersteller bot die Android-App auf seiner Abschaltungs-Seite als APK zum Download an.
Mit [jadx](https://github.com/skylot/jadx) dekompiliert, lagen Namen und Formate offen:

```java
private static final String TEMPERATURE_CHARACTERISTIC = "0000fff4-...";
private static final String TIMER_CHARACTERISTIC       = "0000fff5-...";
private static final String SETTINGS_CHARACTERISTIC    = "0000ffd6-...";
```

Besonders nützlich war `ByteArrayBuilderKt`: Dort steht für jeden Befehl, wie die Bytes
zusammengesetzt werden. Und `TemperatureSensorsMapper` bestätigte die acht Kanäle.

Zwei Befehle wurden am Gerät nachgeprüft, bevor der Rest übernommen wurde:
`FFD6` schaltete das Display tatsächlich auf °F (und zurück), und `FFD1` ist die Uhr.

## 4. Den Datenverkehr umleiten

Der Hostname aus den App-Ressourcen (`R.string.endPoint`) wurde im eigenen Router auf einen
Rechner im Heimnetz gezeigt. Dort lief [`tools/listener.py`](../tools/listener.py): Es nimmt jede
Verbindung an, erkennt TLS am ersten Byte und zerlegt den ClientHello.

Erste Erkenntnis: Das Gerät meldet sich nach dem WLAN-Beitritt **gar nicht**. Erst nachdem per
Bluetooth eine Besitzer-ID auf `FFD4` geschrieben wurde (die App tut das beim Koppeln), zeigte
das Display „Paired to …“ und das Gerät baute eine Verbindung auf.

Zweite Erkenntnis aus dem ClientHello: TLS 1.2, kein SNI, alte CBC-Suites.

## 5. Prüft das Gerät das Zertifikat?

[`tools/tls_listener.py`](../tools/tls_listener.py) beantwortet genau diese Frage. Es bietet
TLS mit einem selbstsignierten Zertifikat an und protokolliert, ob der Handshake klappt oder
mit einem Alert abbricht.

Er klappte. Damit war der ganze Rest des ursprünglichen Plans, Firmware sichern und die
CA-Datei im Flash tauschen, hinfällig. Entschlüsselt lag die erste Zeile offen:

```
GET /relay/<Besitzer>/<Seriennummer> HTTP/1.1
Upgrade: websocket
```

## 6. Den Server nachbauen

Die App enthält neben dem Bluetooth-Code auch den WebSocket-Code. Beide benutzen dieselben
Befehle, nur mit anderer Adressierung: aus der UUID `FFF4` wird die Kennung `0F 0F 0F 04`.
Damit war klar, was der Server können muss, bevor er geschrieben wurde.

Getestet wurde zuerst gegen ein nachgebautes Gerät (ein Python-Skript, das sich wie die
GrillEye verhält), erst danach gegen das echte.

## Werkzeuge in diesem Projekt

| Datei | Zweck |
|---|---|
| [`gatt_dump.py`](../tools/gatt_dump.py) | alle Dienste auslesen, Notifications mitschreiben |
| [`live_temps.py`](../tools/live_temps.py) | Temperaturen live dekodiert anzeigen |
| [`adv_scan.py`](../tools/adv_scan.py) | Werbepakete ansehen (passiv) |
| [`send_cmd.py`](../tools/send_cmd.py) | einen Befehl senden, vorher/nachher alles lesen |
| [`set_clock.py`](../tools/set_clock.py) | Uhr des Geräts stellen |
| [`wifi_provision.py`](../tools/wifi_provision.py) | WLAN einrichten, Status lesen, WLAN löschen |
| [`listener.py`](../tools/listener.py) | jede Verbindung protokollieren, TLS-ClientHello zerlegen |
| [`tls_listener.py`](../tools/tls_listener.py) | prüfen, ob ein selbstsigniertes Zertifikat genügt |

## Grundregeln, die sich bewährt haben

- **Erst lesen, dann schreiben.** Die ersten Schritte verändern am Gerät nichts.
- **Vor jedem Schreibzugriff fragen**, wer das Gerät besitzt, und nur einen Befehl auf einmal
  schicken, mit Lesen davor und danach.
- **Beobachtung schlägt Vermutung.** Jede aus der App gelesene Bedeutung wurde am echten Gerät
  gegengeprüft, bevor darauf aufgebaut wurde.
- **Zurückschalten können.** Nach jedem Test wurde der alte Zustand wiederhergestellt.
