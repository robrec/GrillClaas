"""GrillEye Pro+ per Bluetooth in ein WLAN bringen (Ablauf wie in der App 1.6.0).

Aufruf:
  wifi_provision.py --scan                  nur Netze auflisten
  wifi_provision.py --ssid "Name"           einrichten; Passwort aus der Umgebungsvariable GE_WIFI_PSK
  wifi_provision.py --ssid "Name" --nm      Passwort aus NetworkManager lesen (nmcli -s), ohne es auszugeben
  wifi_provision.py --status                nur verbundenes Netz und IP lesen
  wifi_provision.py --clear                 gespeichertes WLAN löschen (FFE5 = FF)

Das Passwort wird nie ausgegeben oder gespeichert.
"""
import argparse
import asyncio
import os
import subprocess
import sys

from gc_common import resolve
from bleak import BleakClient

U = "0000{}-0000-1000-8000-00805f9b34fb".format
WIFI_NETWORKS = U("ffe5")
PASSWORD = U("ffe2")
CONNECTED_NAME = U("ffe4")
DEVICE_IP = U("ffe6")
SIGNAL = U("ffe3")
TYPES = {1: "offen", 2: "WEP", 3: "WPA", 4: "WPA2"}


def cstr(b: bytes) -> str:
    return b.split(b"\x00", 1)[0].decode("utf-8", "replace")


def ip_from(b: bytes) -> str:
    if len(b) >= 4 and any(b[:4]):
        # Byte-Reihenfolge unbekannt: beide zeigen
        return f"{'.'.join(map(str, b[:4]))} (rückwärts {'.'.join(map(str, reversed(b[:4])))})"
    return "0.0.0.0"


async def status(c):
    name = await c.read_gatt_char(CONNECTED_NAME)
    ip = await c.read_gatt_char(DEVICE_IP)
    sig = await c.read_gatt_char(SIGNAL)
    print(f"verbunden mit: {cstr(bytes(name)) or '-'}  roh={bytes(name).hex(' ')}")
    print(f"IP: {ip_from(bytes(ip))}  roh={bytes(ip).hex(' ')}")
    print(f"Signal: roh={bytes(sig).hex(' ')}")
    return bytes(ip)


async def scan(c):
    q: asyncio.Queue = asyncio.Queue()
    await c.start_notify(WIFI_NETWORKS, lambda _, d: q.put_nowait(bytes(d)))
    await c.write_gatt_char(WIFI_NETWORKS, b"\x00", response=True)
    first = await asyncio.wait_for(q.get(), 30)
    count = first[1]
    print(f"Antwort auf Suche: {first.hex(' ')} -> {count} Netze")
    nets = []
    for i in range(1, count + 1):
        await c.write_gatt_char(WIFI_NETWORKS, bytes([i]), response=True)
        d = await asyncio.wait_for(q.get(), 10)
        sig = d[1] - 256 if d[1] > 127 else d[1]
        net = {"index": d[0], "signal": sig, "type": TYPES.get(d[2], f"? {d[2]}"), "ssid": cstr(d[3:])}
        nets.append(net)
        print(f"  [{net['index']:2}] {net['ssid']:<18} {net['type']:<5} Signal {net['signal']}  roh={d.hex(' ')}")
    await c.stop_notify(WIFI_NETWORKS)
    return nets


def password(args) -> str:
    if args.nm:
        r = subprocess.run(["nmcli", "-s", "-g", "802-11-wireless-security.psk", "connection", "show", args.ssid],
                           capture_output=True, text=True)
        pw = r.stdout.strip()
        if r.returncode != 0 or not pw:
            sys.exit("Passwort nicht aus NetworkManager lesbar (Verbindung heißt dort vielleicht anders)")
        return pw
    pw = os.environ.get("GE_WIFI_PSK", "")
    if not pw:
        sys.exit("GE_WIFI_PSK nicht gesetzt")
    return pw


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--addr", default=None, help="BLE-Adresse; ohne Angabe wird gesucht")
    ap.add_argument("--scan", action="store_true")
    ap.add_argument("--status", action="store_true")
    ap.add_argument("--clear", action="store_true")
    ap.add_argument("--ssid")
    ap.add_argument("--nm", action="store_true")
    ap.add_argument("--wait", type=float, default=60)
    a = ap.parse_args()
    ADDR_ARG = resolve(a.addr)

    async with BleakClient(ADDR_ARG, timeout=20) as c:
        if a.status:
            await status(c)
            return
        if a.clear:
            await c.write_gatt_char(WIFI_NETWORKS, b"\xff", response=True)
            print("WLAN gelöscht (FFE5 = FF)")
            await asyncio.sleep(2)
            await status(c)
            return
        nets = await scan(c)
        if a.scan or not a.ssid:
            return
        # SSIDs können wegen der 20-Byte-Pakete abgeschnitten sein: Präfix-Vergleich
        match = [n for n in nets if n["ssid"] and a.ssid.startswith(n["ssid"])]
        if not match:
            sys.exit("SSID nicht gefunden")
        # gleiche SSID von mehreren Access Points: den stärksten nehmen
        net = max(match, key=lambda n: n["signal"])
        print(f"gewählt: [{net['index']}] {net['ssid']} Signal {net['signal']} ({len(match)} Treffer)")
        pw = password(a).encode()
        q: asyncio.Queue = asyncio.Queue()
        await c.start_notify(PASSWORD, lambda _, d: q.put_nowait(bytes(d)))
        print(f"sende Passwort ({len(pw)} Zeichen) für Netz {net['index']} …")
        await c.write_gatt_char(PASSWORD, bytes([net["index"], len(pw)]) + pw, response=True)
        del pw
        try:
            d = await asyncio.wait_for(q.get(), 45)
            print(f"Antwort: {d.hex(' ')} -> {'OK' if len(d) > 1 and d[1] == 1 else 'FEHLER'}")
        except asyncio.TimeoutError:
            print("keine Antwort auf das Passwort innerhalb von 45 s")
        for _ in range(int(a.wait // 5)):
            ip = await status(c)
            if any(ip[:4]):
                break
            await asyncio.sleep(5)


asyncio.run(main())
