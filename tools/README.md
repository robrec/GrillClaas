# Werkzeuge

Python-Skripte für Bluetooth und zum Untersuchen des Datenverkehrs. Gebraucht werden sie
für die Docker-Variante (WLAN einrichten) und für eigene Untersuchungen.
Die ESP32-Variante kann das alles selbst.

```sh
python3 -m venv .venv && .venv/bin/pip install bleak
.venv/bin/python live_temps.py
```

Die Skripte suchen die GrillEye selbst über ihren Werbenamen. Mit einer Adresse als erstem
Argument oder in `GRILLEYE_ADDR` geht es schneller.

| Datei | Zweck | schreibt aufs Gerät |
|---|---|---|
| `live_temps.py` | Temperaturen live anzeigen | nein |
| `gatt_dump.py` | alle Dienste und Werte auslesen, Notifications mitschreiben | nein |
| `adv_scan.py` | Werbepakete ansehen | nein |
| `set_clock.py` | Uhr des Geräts stellen | ja (FFD1) |
| `send_cmd.py` | einen Befehl schicken, vorher und nachher alles lesen | ja |
| `wifi_provision.py` | WLAN suchen, einrichten, Status lesen, löschen | ja |
| `listener.py` | jede Verbindung protokollieren, TLS-ClientHello zerlegen | nein |
| `tls_listener.py` | prüfen, ob das Gerät ein selbstsigniertes Zertifikat annimmt | nein |

## WLAN einrichten

```sh
.venv/bin/python wifi_provision.py --scan                  # nur anzeigen, was das Gerät sieht
GE_WIFI_PSK='…' .venv/bin/python wifi_provision.py --ssid "Mein WLAN"
.venv/bin/python wifi_provision.py --nm --ssid "Mein WLAN" # Passwort aus dem NetworkManager
.venv/bin/python wifi_provision.py --status                # verbundenes WLAN und IP
.venv/bin/python wifi_provision.py --clear                 # gespeichertes WLAN löschen
```

Das Passwort wird nie ausgegeben oder gespeichert. Es landet allerdings im Flash der GrillEye;
`--clear` löscht es dort wieder.

Danach fehlt noch der Besitzer, sonst verbindet sich das Gerät nicht:

```sh
.venv/bin/python send_cmd.py --char ffd4 --raw \
    "$(printf ':meinserver01' | xxd -p)" "$(printf 'GrillClaas' | xxd -p)"
```

## Vorsicht

`send_cmd.py` schreibt direkt auf das Gerät. Schicke nur Befehle, deren Bedeutung in
[docs/protocol.md](../docs/protocol.md) steht, und immer nur einen auf einmal.
Mehr als 20 Byte am Stück haben bei der Pro+ die Bluetooth-Verbindung abbrechen lassen.
