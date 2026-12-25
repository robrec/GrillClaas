# GrillEye Pro+: Protokoll

Alles hier ist am Gerät geprüft oder aus der offiziellen Android-App „GrillEye PRO“ 1.6.0
(`com.grilleye.pro`) gelesen, die der Hersteller auf seiner Abschaltungs-Seite zum Download anbot.
Dekompiliert mit [jadx](https://github.com/skylot/jadx). Relevante Klassen:
`extentions/Bluetooth` (UUIDs), `extentions/ByteArrayBuilderKt` (Befehle),
`data/repository/BleRepositoryImpl`, `data/repository/WebSocketsRepositoryImpl`,
`data/mappers/UUIDS`, `data/mappers/TemperatureSensorsMapper`.

Geräte-Kennung: Modell GE0003, FCC ID 2AKBS-GE0003. TI CC3200 (WLAN) + TI CC2541 (Bluetooth).
Werbename über Bluetooth: `GrillEye2`. Die App kennt außerdem `GrillEyePRO` und `GrillEye® PRO Plus`.

## Zwei Wege zum selben Protokoll

| | Bluetooth | WLAN |
|---|---|---|
| Transport | GATT, keine Kopplung nötig | TLS-WebSocket zur Cloud |
| Adressierung | 16-Bit-UUID der Characteristic | 4 Byte Kennung am Anfang der Nachricht |
| Beispiel Temperatur | Notify auf `FFF4` | Nachricht beginnt mit `0F 0F 0F 04` |

Die 4-Byte-Kennung ist die UUID in Nibbles: `FFF4` wird zu `0F 0F 0F 04`, `FFD6` zu `0F 0F 0D 06`,
`2A25` zu `02 0A 02 05`. Nur die Kennung senden heißt „lies diesen Wert“,
Kennung plus Daten heißt „schreibe“. Die Antwort trägt dieselbe Kennung.

## Characteristics

Alle UUIDs sind `0000xxxx-0000-1000-8000-00805f9b34fb`.

| UUID | Name in der App | Richtung | Format |
|---|---|---|---|
| FFF4 | TEMPERATURE | notify, ca. 1/s | 20 Byte, siehe unten |
| FFF1 | SET_NAME | write | `[Fühler 1–8]` + 12 Zeichen Display-Text |
| FFF2 | SET_MAX_TEMP | read/write | 8 × int16 LE, Ziel-/Höchsttemperatur, `-50` = aus |
| FFF3 | SET_MIN_TEMP | read/write | 8 × int16 LE, Mindesttemperatur, `-50` = aus |
| FFF5 | TIMER | write | `[Fühler 1–8, Befehl, Sekunden uint32 LE]` |
| FFF6 | SET_NOTIFICATION | write/notify | 8 Byte Alarm: siehe „Alarme“ |
| FFD1 | TIME_STAMP | read/write | uint32 LE, Sekunden seit 2000-01-01 00:00 Ortszeit |
| FFD2 | LOG_LENGTH | read/write | 3 Byte, Länge des Verlaufs im Gerät |
| FFD3 | LOG | read/write | Verlauf, abgefragt mit `[a, b, c]`, löschen mit `AF` |
| FFD4 | MOBILE_NAME | write | Besitzer-ID oder Name des Steuergeräts, ≤ 18 Zeichen |
| FFD5 | COOL_DOWN | read/write | 1 Byte Abkühlzeit |
| FFD6 | SETTINGS | read/write | `[Einheit, Summer stumm, Abbruch-Alarm]`, je `FF` an / `00` aus |
| FFE2 | PASSWORD | write/notify | WLAN-Passwort setzen, Antwort `[Index, 1=OK]` |
| FFE3 | SIGNAL | read | WLAN-Signalstärke |
| FFE4 | CONNECTED_WIFI_NAME | read | Name des verbundenen WLANs |
| FFE5 | WIFI_NETWORKS | read/write/notify | WLAN-Suche und -Liste; `FF` löscht das WLAN |
| FFE6 | DEVICE_IP | read | 4 Byte IPv4, `00 00 00 00` = nicht verbunden |
| 2A25 | SERIAL_NUMBER | read | Bluetooth-MAC rückwärts |
| 2A26 | FIRMWARE_VERSION | read | z. B. `001.131` (das ist der Bluetooth-Chip) |
| 2A19 | Battery Level | read/notify | Akku in Prozent |

## FFF4: Temperaturen (20 Byte)

| Byte | Inhalt |
|---|---|
| 0–15 | 8 × int16 LE, Fühler 1–8 in Buchsen-Reihenfolge, **ganze °C**, `-50` (`CE FF`) = kein Fühler |
| 16 | Signalqualität |
| 17 | unbekannt, wird von der App nicht gelesen |
| 18 | Akku in Prozent |
| 19 | Preset-Status |

Beispiel: `17 00 29 00 ce ff … 02 04 3c 01` = Fühler 1 bei 23 °C, Fühler 2 bei 41 °C,
3–8 nicht gesteckt, Akku 60 %.

**Wichtig:** Die Werte kommen immer in °C, auch wenn das Display auf °F steht. Die Einheit in
`FFD6` betrifft nur die Anzeige am Gerät und die Einheit, in der die Grenzwerte gelten.

## Befehle

### Grenzwerte (FFF2 / FFF3)
Je 8 × int16 LE in der **Einheit des Displays** (siehe `FFD6`). `-50` schaltet den Alarm aus.
Nur ein Höchstwert bedeutet „Alarm bei Erreichen“, Mindest- plus Höchstwert bedeutet
„Alarm außerhalb des Bereichs“.

### Display-Text (FFF1)
`[Fühler 1–8]` + zwei Blöcke à 6 Zeichen, Großbuchstaben, mit Leerzeichen aufgefüllt.
Ohne Preset sendet die App `NO    PRESET`.
Beispiel Rind medium rare: `01 'BEEF  ' 'M RARE'`.

### Timer (FFF5)
`[Fühler 1–8, Befehl, Sekunden als uint32 LE]`

| Befehl | Bedeutung |
|---|---|
| `0x00` | löschen |
| `0x55` | starten |
| `0xAA` | stoppen |

### Alarme (FFF6)
Vom Gerät kommen 8 Byte, eins je Fühler:

| Wert | Bedeutung |
|---|---|
| 1 | unter dem Bereich |
| 2 | über dem Bereich |
| 4 | Timer abgelaufen |
| 8 | Ziel erreicht |

Zum Quittieren schickt man 8 Byte zurück: `0x00` an der Stelle des Fühlers, sonst `0x80`.

### Einstellungen (FFD6)
`[Einheit, Summer stumm, Alarm bei Verbindungsabbruch]`, je `FF` für an und `00` für aus.
Einheit `FF` = °F. Am Gerät geprüft: Das Display schaltet sofort um.

### Uhr (FFD1)
uint32 LE, Sekunden seit dem 1.1.2000 um 00:00 **Ortszeit**. Die App stellt die Uhr, sobald
sie um mehr als 3 Sekunden abweicht. Ungestellt zählt das Gerät ab dem Einschalten.

## WLAN-Einrichtung über Bluetooth

1. `FFE5` und `FFE2` abonnieren (CCCD `01 00`).
2. `00` nach `FFE5` schreiben: Das Gerät sucht und meldet per Notify `[FF, Anzahl, …]`.
3. Für jeden Index `n` von 1 bis Anzahl: `n` nach `FFE5` schreiben.
   Antwort: `[Index, Signal (int8), Verschlüsselung, Name …]`
   Verschlüsselung: 1 offen, 2 WEP, 3 WPA, 4 WPA2.
   Der Name kann im 20-Byte-Paket abgeschnitten sein, deshalb mit dem Präfix vergleichen.
4. `[Index, Länge] + Passwort` nach `FFE2` schreiben.
   Antwort: `[Index, 1]` bei Erfolg, sonst Fehler.
5. Besitzer setzen (siehe unten), sonst baut das Gerät keine Verbindung auf.

Ein gespeichertes WLAN-Passwort lässt sich **nicht** auslesen: `FFE2` ist nur zum Schreiben da.

## Die Cloud-Verbindung

Das Gerät verbindet sich nach dem Einschalten mit seinem fest eingebauten Hostnamen:

```
GET /relay/<Besitzer-ID>/<Seriennummer> HTTP/1.1
Upgrade: websocket
Connection: Upgrade
Host: api.grilleye.com
X-Atmosphere-Binary: true
isGrillEye: true
Sec-WebSocket-Version: 13
Sec-WebSocket-Key: <zufällig>
Authorization: <gerätespezifisch>
```

- **Port 443, TLS 1.2, kein SNI.** Angebotene Cipher-Suites sind alt
  (ECDHE-RSA-AES256-CBC-SHA, RSA-AES256-CBC-SHA, RSA-AES128/256-CBC-SHA256, auch RC4).
  GrillClaas bietet nur die CBC-Suites an, kein RC4.
- **Das Gerät prüft das Zertifikat nicht.** Ein selbstsigniertes für den Original-Hostnamen
  reicht. Ein Eingriff in die Firmware ist nicht nötig.
- **Besitzer-ID:** Die App schreibt `":" + <ID>` nach `FFD4`. Ohne gesetzten Besitzer verbindet
  sich das Gerät nach dem Einschalten gar nicht. Im Pfad erscheint die ID auf 16 Zeichen gekürzt.
- **Seriennummer:** die Bluetooth-MAC rückwärts, als Hex, auf 18 Zeichen aufgefüllt.
- **Danach** fließen binäre WebSocket-Nachrichten im oben beschriebenen Format.

## Nachrichten-Kennungen über WebSocket

| Kennung | Name | entspricht |
|---|---|---|
| `0F 0F 0F 04` | TEMP | FFF4 |
| `0F 0F 0F 03` | MINTEMP | FFF3 |
| `0F 0F 0F 02` | MAXTEMP | FFF2 |
| `0F 0F 0F 01` | NAMES | FFF1 |
| `0F 0F 0F 05` | TIMER | FFF5 |
| `0F 0F 0F 06` | ALARM | FFF6 |
| `0F 0F 0D 01` | TIME_STAMP | FFD1 |
| `0F 0F 0D 02` | LOG_LENGTH | FFD2 |
| `0F 0F 0D 03` | LOG | FFD3 |
| `0F 0F 0D 05` | COOL_DOWN | FFD5 |
| `0F 0F 0D 06` | SETTINGS | FFD6 |
| `0F 0F 0D 00` | RESET_LOG | – |
| `0F 0F 0E 03` | SIGNAL | FFE3 |
| `0F 0F 0E 04` | WIFI_NAME | FFE4 |
| `0F 0F 0E 05` | UPDATE | FFE5 |
| `02 0A 02 05` | SERIAL | 2A25 |
| `02 0A 02 06` | FIRMWARE | 2A26 |

Zwei Sonderfälle in den Nachrichten vom Gerät:

- `0F 0F 0E 06` mit `01` oder `00` im fünften Byte meldete in der Cloud, ob die GrillEye
  gerade erreichbar ist. Beim eigenen Server kommt das nicht vor.
- Bei `TEMP` stehen Signal, Akku und Preset-Status in den **letzten drei Bytes** der Nachricht,
  nicht an fester Stelle.

## Was nicht stimmt, wenn man von der GrillEye Classic ausgeht

Für die Classic gibt es eine [Protokoll-Analyse](https://github.com/ComictypX/ha-grilleye-classic).
Die Pro+ ist anders:

| | Classic | Pro+ |
|---|---|---|
| Temperaturen | Zehntel °C, 6 Kanäle | ganze °C, 8 Kanäle |
| Anmeldung | 15-Byte-Login auf FFF2 | keine |
| FFF5 | 6-Byte-Befehle | **Timer** |
| Einheit °C/°F | `02 00`/`02 01` auf FFF5 | FFD6 |
| passiv mitlesen | Temperaturen in den Werbepaketen | **nichts**, nur über Verbindung |

Die Befehle der Classic auf `FFF5` wurden an der Pro+ getestet: Sie bewirken nichts,
weil `FFF5` dort der Timer ist.
